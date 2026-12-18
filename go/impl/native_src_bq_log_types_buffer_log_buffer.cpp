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
/*!
 * \class bq::log_buffer
 *
 * \author pippocao
 * \date 2024/12/06
 */

#include "native_src_bq_log_types_buffer_log_buffer.h"
#include "native_src_bq_log_types_buffer_block_list.h"
#include "native_src_bq_log_global_log_vars.h"

namespace bq {
    void init_log_thread_info(log_thread_info& info)
    {
        bq::string thread_name = bq::platform::thread::get_current_thread_name();
        info.thread_name_len_ = static_cast<uint8_t>(bq::min_value(static_cast<size_t>(MAX_THREAD_NAME_LEN), thread_name.size()));
        if (info.thread_name_len_ > 0) {
            memcpy(info.thread_name_, thread_name.c_str(), info.thread_name_len_);
        }
        info.thread_id_ = bq::platform::thread::get_current_thread_id();
    }

    static const bool fast_state_no_reallocate = false;

    static void clear_fast_state(_api_fast_log_thread_state& state)
    {
        state.buffer_key = 0;
        state.need_reallocate = &fast_state_no_reallocate;
    }

    bq_forceinline static void mark_block_removed(block_node_head* block, bool removed)
    {
        block->get_misc_data<log_buffer::block_misc_data>().is_removed().store_release(removed);
    }
    bq_forceinline static bool is_block_removed(block_node_head* block)
    {
        if (block->get_misc_data<log_buffer::block_misc_data>().is_removed().load_raw()) {
            // inter thread sync
            if (block->get_misc_data<log_buffer::block_misc_data>().is_removed().load_acquire()) {
                return true;
            }
        }
        return false;
    }
    bq_forceinline static void mark_block_need_reallocate(block_node_head* block, bool need_reallocate)
    {
        block->get_misc_data<log_buffer::block_misc_data>().need_reallocate_ = need_reallocate;
    }
    bq_forceinline static bool is_block_need_reallocate(block_node_head* block)
    {
        return block->get_misc_data<log_buffer::block_misc_data>().need_reallocate_;
    }

    log_buffer::log_tls_buffer_info::~log_tls_buffer_info()
    {
#if defined(BQ_JAVA)
        if (java_.buffer_obj_for_lp_buffer_
            || java_.buffer_obj_for_hp_buffer_
            || java_.buffer_obj_for_oversize_buffer_) {
            bq::platform::jni_env env;
            if (env.env) {
                if (java_.buffer_obj_for_lp_buffer_) {
                    bq::platform::remove_global_ref_async(java_.buffer_obj_for_lp_buffer_);
                    java_.buffer_obj_for_lp_buffer_ = NULL;
                }
                if (java_.buffer_obj_for_hp_buffer_) {
                    bq::platform::remove_global_ref_async(java_.buffer_obj_for_hp_buffer_);
                    java_.buffer_obj_for_hp_buffer_ = NULL;
                }
                if (java_.buffer_obj_for_oversize_buffer_) {
                    bq::platform::remove_global_ref_async(java_.buffer_obj_for_oversize_buffer_);
                    java_.buffer_obj_for_oversize_buffer_ = NULL;
                }
            }
        }
#endif
    }

    log_buffer::log_tls_info::~log_tls_info()
    {
        // first: a later log from another thread_local destructor must take the slow path
        if (fast_state_) {
            clear_fast_state(*fast_state_);
            fast_state_ = nullptr;
            fast_state_buffer_id_ = 0;
        }
        if (log_map_) {
            for (auto pair : *log_map_) {
                bq::shared_ptr<destruction_mark> destruction_protector = pair.value()->destruction_mark_;
                if (!destruction_protector.get()) {
                    // Impossible Path! Only for [-Werror=null-dereference]
                    continue;
                }
                bq::platform::scoped_spin_lock lock(destruction_protector->lock_);
                // make sure log_buffer obj is still alive.
                if (!destruction_protector->is_destructed_) {
                    // Avoid ABA problem with oversize buffer temporary reference.
                    auto* buffer_info = pair.value();
                    auto* log_buf = buffer_info->buffer_;
                    if (log_buf) {
                        bq::platform::scoped_spin_lock_write_crazy w_lock(log_buf->temprorary_oversize_buffer_.array_lock_);
                        for (auto& os_buf : log_buf->temprorary_oversize_buffer_.buffers_array_) {
                            auto& ctx = os_buf->buffer_.get_misc_data<context_head>();
                            if (ctx.get_tls_info() == buffer_info && ctx.version_ == log_buf->get_version()) {
                                os_buf->is_thread_finished_ = true;
                            }
                        }
                    }
                    if (pair.value()->cur_block_) {
                        pair.value()->cur_block_->get_misc_data<log_buffer::block_misc_data>().context_.is_thread_finished_ = true;
                        mark_block_removed(pair.value()->cur_block_, true);
                    } else {
                        while (true) {
                            auto finish_mark_handle = pair.value()->buffer_->lp_buffer_.alloc_write_chunk(sizeof(context_head));
                            bq::scoped_log_buffer_handle<miso_ring_buffer> scoped_handle(pair.value()->buffer_->lp_buffer_, finish_mark_handle);
                            if (enum_buffer_result_code::success == finish_mark_handle.result) {
                                auto* context = reinterpret_cast<context_head*>(finish_mark_handle.data_addr);
                                context->version_ = pair.value()->buffer_->version_;
                                context->set_tls_info(pair.value());
                                context->is_thread_finished_ = true;
                                context->seq_ = pair.value()->wt_data_.current_write_seq_++;
                                context->is_external_ref_ = false;
                                break;
                            }
                        }
                    }
                } else {
                    bq::util::aligned_delete(pair.value());
                }
            }
            // the entries in the map will be destructed by consumer thread of log_buffer.
            delete log_map_;
            log_map_ = nullptr;
        }
        cur_log_buffer_id_ = 0;
        cur_buffer_info_ = nullptr;
    }

    BQ_TLS_NON_POD_INLINE_IMPL(log_buffer::log_tls_info, log_tls_info_)

    void log_buffer::log_tls_info::bind_fast_state(_api_fast_log_thread_state* state)
    {
        // The inline path stores the raw counter: a thread is bound once the clock is anchored and the anchor saved
        // for recovery. Until then (x86 measures the counter frequency for 20 ms) it keeps taking the slow path.
        if (fast_state_ != state) {
            bq::platform::fast_clock_anchor anchor;
            if (!bq::platform::fast_clock_get_anchor(anchor)) {
                return;
            }
            meta_registry::instance().save_clock_anchor(anchor);
        }
        fast_state_ = state;
        fast_state_buffer_id_ = cur_log_buffer_id_;
        publish_fast_state(cur_buffer_info_ ? cur_buffer_info_->cur_block_ : nullptr);
    }

    void log_buffer::log_tls_info::publish_fast_state(block_node_head* block)
    {
        if (!fast_state_) {
            return;
        }
        if (!block) {
            clear_fast_state(*fast_state_);
            return;
        }
        block->get_buffer().fill_fast_log_thread_state(*fast_state_);
        fast_state_->need_reallocate = &block->get_misc_data<block_misc_data>().need_reallocate_;
        fast_state_->buffer_key = ~fast_state_buffer_id_;
    }

    uint16_t log_buffer::recovery_run_version()
    {
        auto* inst = instance_storage::get();
        return inst ? inst->run_version() : 0;
    }

    log_buffer::log_buffer(log_buffer_config& config)
        : config_(config)
        , hp_buffer_(config_, BLOCKS_PER_GROUP_NODE)
        , lp_buffer_(config_)
        , hp_buffer_max_alloc_size_(UINT32_MAX)
        // instance_storage::get() is null when the platform does not support mmap (or the instance
        // could not be claimed); there is nothing to recover then
        , version_(config_.need_recovery ? recovery_run_version() : 0)
        , destruction_mark_(bq::make_shared<destruction_mark>())
        , current_oversize_buffer_index_(0)
    {
        static bq::platform::atomic<uint64_t> id_generator(0);
        id_ = id_generator.add_fetch_relaxed(1);
        const_cast<log_buffer_config&>(config_).default_buffer_size = bq::max_value((uint32_t)(16 * BQ_CACHE_LINE_SIZE), bq::roundup_pow_of_two(config_.default_buffer_size));
        if (config_.need_recovery) {
            auto* inst = instance_storage::get();
            auto& misc = lp_buffer_.get_mmap_misc_data<lp_buffer_head_misc>();
            const uint64_t serial = inst ? inst->run_serial() : 0;
            if (inst) {
                // data from another instance (copied directory) or older than the
                // recovery window is unreachable via version numbers anyway; the
                // serial check also covers wrap-around collisions of run_version
                const bool stale = misc.saved_run_serial_ == 0
                    || serial <= misc.saved_run_serial_
                    || serial - misc.saved_run_serial_ > MAX_RECOVERY_VERSION_RANGE;
                if (stale) {
                    discard_recovery_data();
                }
                misc.saved_version_ = static_cast<uint16_t>(version_);
                misc.saved_run_serial_ = serial;
            }
            rt_cache_.current_reading_.version_ = static_cast<uint16_t>(version_ - MAX_RECOVERY_VERSION_RANGE);
            prepare_and_fix_recovery_data();
        } else {
            assert(lp_buffer_.get_mmap_misc_data<lp_buffer_head_misc>().saved_version_ == 0 && "invalid lp_buffer_head_misc init value");
            rt_cache_.current_reading_.version_ = 0;
        }
        rt_cache_.current_reading_.is_in_recovery_reading_
            = (rt_cache_.current_reading_.version_ != version_);

        block_node_head::alignment_assert();

        assert((BQ_POD_RUNTIME_OFFSET_OF(log_tls_buffer_info, wt_data_) % BQ_CACHE_LINE_SIZE == 0) && "log_tls_buffer_info current_write_seq_ must be 64 bytes aligned");
        assert((BQ_POD_RUNTIME_OFFSET_OF(log_tls_buffer_info, rt_data_) % BQ_CACHE_LINE_SIZE == 0) && "log_tls_buffer_info current_read_seq_ must be 64 bytes aligned");
    }

    log_buffer::~log_buffer()
    {
        bq::platform::scoped_spin_lock lock(destruction_mark_->lock_);
        destruction_mark_->is_destructed_ = true;
    }

    log_buffer_write_handle log_buffer::alloc_write_chunk_full_impl(log_tls_buffer_info& tls_buffer, uint32_t size, uint32_t ext_info_size, uint64_t current_epoch_ms)
    {
        block_node_head*& block_cache = tls_buffer.cur_block_;
        uint64_t& thread_last_update_epoch_ms = tls_buffer.last_update_epoch_ms_;
        uint64_t& thread_update_times = tls_buffer.update_times_;

        // frequency check
        bool is_high_frequency = (bool)block_cache || tls_buffer.fast_mode_;
        BQ_UNLIKELY_IF(current_epoch_ms >= thread_last_update_epoch_ms + HP_BUFFER_CALL_FREQUENCY_CHECK_INTERVAL)
        {
            if (thread_update_times < config_.high_frequency_threshold_per_second && !tls_buffer.fast_mode_) {
                is_high_frequency = false;
            }
            thread_last_update_epoch_ms = current_epoch_ms;
            thread_update_times = 0;
        }
        if (++thread_update_times >= config_.high_frequency_threshold_per_second) {
            is_high_frequency = true;
            thread_last_update_epoch_ms = current_epoch_ms;
            thread_update_times = 0;
        }
        log_buffer_write_handle result;
        bool is_invalid_hp_size = is_high_frequency && (size > hp_buffer_max_alloc_size_);
        while (!is_invalid_hp_size) {
            if (is_high_frequency) {
                BQ_UNLIKELY_IF(!block_cache)
                {
                    set_cur_block(tls_buffer, alloc_new_hp_block());
                }
                else BQ_UNLIKELY_IF(is_block_need_reallocate(block_cache))
                {
                    mark_block_removed(block_cache, true); // mark removed
                    set_cur_block(tls_buffer, alloc_new_hp_block());
                }
                result = block_cache->get_buffer().alloc_write_chunk(size);
                result.ext_info_reserved = false;
                if (enum_buffer_result_code::err_not_enough_space == result.result) {
                    switch (config_.policy) {
                    case log_memory_policy::auto_expand_when_full:
                        // discard result and switch to high frequency mode and try again
                        block_cache->get_buffer().commit_write_chunk(result);
                        mark_block_removed(block_cache, true); // mark removed
                        set_cur_block(tls_buffer, alloc_new_hp_block());
                        continue;
                    case log_memory_policy::block_when_full:
                        result.result = enum_buffer_result_code::err_wait_and_retry;
                        break;
                    default:
                        break;
                    }
                }
                break;
            } else {
                result = lp_buffer_.alloc_write_chunk(size + ext_info_size + static_cast<uint32_t>(sizeof(context_head)));
                if (enum_buffer_result_code::success == result.result) {
                    auto* context = reinterpret_cast<context_head*>(result.data_addr);
                    context->version_ = version_;
                    context->is_thread_finished_ = false;
                    context->seq_ = tls_buffer.wt_data_.current_write_seq_++;
                    context->is_external_ref_ = false;
                    context->set_tls_info(&tls_buffer);
                    result.data_addr += sizeof(context_head);
                } else if (enum_buffer_result_code::err_not_enough_space == result.result) {
                    switch (config_.policy) {
                    case log_memory_policy::auto_expand_when_full:
                        is_high_frequency = true;
                        thread_last_update_epoch_ms = current_epoch_ms;
                        thread_update_times = 0;
                        // discard result and switch to high frequency mode and try again
                        lp_buffer_.commit_write_chunk(result);
                        continue;
                    case log_memory_policy::block_when_full:
                        result.result = enum_buffer_result_code::err_wait_and_retry;
                        break;
                    default:
                        break;
                    }
                }
                if (block_cache) {
                    mark_block_removed(block_cache, true); // mark removed;
                    set_cur_block(tls_buffer, nullptr);
                }
                break;
            }
        }

        // For chunks larger than lp_buffer size and hp_buffer size.
        BQ_UNLIKELY_IF((is_invalid_hp_size || enum_buffer_result_code::err_alloc_size_invalid == result.result) && size > 0)
        {
            return wt_alloc_oversize_write_chunk(size + ext_info_size, current_epoch_ms);
        }
        return result;
    }

    void log_buffer::commit_write_chunk_full_impl(log_tls_buffer_info& tls_buffer_info, const log_buffer_write_handle& handle)
    {
        block_node_head*& block_cache = tls_buffer_info.cur_block_;
        bool is_high_frequency = (block_cache != nullptr);
        if (is_high_frequency) {
            block_cache->get_buffer().commit_write_chunk(handle);
        } else {
            if (handle.result == enum_buffer_result_code::success) {
                log_buffer_write_handle handle_copy = handle;
                handle_copy.data_addr -= sizeof(context_head);
                auto* context = reinterpret_cast<context_head*>(handle_copy.data_addr);
                bool is_external_ref_ = context->is_external_ref_ && handle.result == enum_buffer_result_code::success;
                BQ_UNLIKELY_IF(is_external_ref_)
                {
                    wt_commit_oversize_write_chunk(handle_copy);
                }
                else
                {
                    lp_buffer_.commit_write_chunk(handle_copy);
                }
            } else {
                lp_buffer_.commit_write_chunk(handle);
            }
        }
    }

    const fast_format_meta* log_buffer::register_fast_log_format(const char* format, uint32_t format_size,
        uint8_t level, uint32_t category_idx, uint8_t format_type,
        const uint8_t* arg_types, uint16_t arg_count)
    {
        return meta_registry::instance().register_format(format, format_size, level, category_idx,
            format_type, arg_types, arg_count);
    }

    const fast_format_meta* log_buffer::resolve_fast_log_meta(uint16_t version, uint64_t old_addr)
    {
        return meta_registry::instance().resolve_recovered(version, old_addr);
    }

    uint64_t log_buffer::convert_fast_record_counter(uint64_t counter)
    {
        uint64_t epoch_ms = 0;
        if (is_current_reading_recovered()) {
            // the counter of another run, maybe of another boot: only that run's saved anchor converts it
            bq::platform::fast_clock_anchor anchor;
            if (meta_registry::instance().resolve_recovered_clock_anchor(get_current_reading_version(), anchor)) {
                epoch_ms = bq::platform::fast_clock_anchor_epoch_ms(anchor, counter);
            }
        } else {
            bq::platform::fast_clock_counter_to_epoch_ms(rt_cache_.fast_record_clock_, counter, epoch_ms);
        }
        // the inline path is bound only once the clock is anchored, so 0 means a damaged or unsaved anchor
        return epoch_ms ? epoch_ms : bq::platform::high_performance_epoch_ms();
    }

#if defined(BQ_UNIT_TEST)
    log_buffer_write_handle log_buffer::test_alloc_fast_record(const fast_format_meta* format, uint32_t args_size)
    {
        auto& tls_info = log_tls_info__get_direct().get_buffer_info(this);
        tls_info.fast_mode_ = true;
        log_buffer_write_handle handle;
        if (!ensure_fast_hp_block(tls_info)) {
            return handle;
        }
        handle = tls_info.cur_block_->get_buffer().alloc_write_chunk(static_cast<uint32_t>(sizeof(log_head_fast_def)) + args_size);
        if (handle.result == enum_buffer_result_code::success) {
            auto& head = *reinterpret_cast<log_head_fast_def*>(handle.data_addr);
            head.timestamp_epoch = log_head_base_def::set_fast(bq::platform::high_performance_epoch_ms());
            head.format_meta_addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(format));
        }
        return handle;
    }

#endif
#if defined(BQ_UNIT_TEST) || defined(BQ_MULTI_INSTANCE_TEST)
    bool log_buffer::is_first_hp_group_memory_mapped()
    {
        auto group = hp_buffer_.first(group_list::lock_type::no_lock);
        if (!group) {
            return false;
        }
        return group.value().get_memory_map_status() != create_memory_map_result::failed;
    }
#endif

#if defined(BQ_LOG_BUFFER_DEBUG)
    void log_buffer::debug_check_read_thread()
    {
        if (log_global_vars::get().is_thread_check_enabled()) {
            if (empty_thread_id_ == read_thread_id_) {
                read_thread_id_ = bq::platform::thread::get_current_thread_id();
            }
            bq::platform::thread::thread_id current_thread_id = bq::platform::thread::get_current_thread_id();
            assert(current_thread_id == read_thread_id_ && "only single thread reading is supported for log_buffer!");
        }
    }
#endif

    log_buffer_read_handle log_buffer::read_chunk_full_impl()
    {
        auto& rt_reading = rt_cache_.current_reading_;
        log_buffer_read_handle read_handle;
        context_verify_result verify_result = context_verify_result::version_invalid;
        refresh_traverse_end_mark();
        bool loop_finished = false;
        // Principle 1 : If the currently processed block or buffer equals traverse_end_block_, and traverse_end_block_is_working_ is true, it means one full traversal loop has been completed.
        // Principle 2 : If, after reaching the latest version and completing a full traversal loop, no data is read, it means there is truly no data available.
        while (!loop_finished) {
            switch (rt_reading.state_) {
            case read_state::lp_buffer_reading:
                if (rt_read_from_lp_buffer(read_handle)) {
                    loop_finished = true;
                    read_handle.data_addr += sizeof(context_head);
                    read_handle.data_size -= static_cast<uint32_t>(sizeof(context_head));
                    break;
                }
                rt_reading.state_ = read_state::next_group_finding;
                rt_recycle_oversize_buffers();
                hp_buffer_.garbage_collect_if_pending();
                break;
            case read_state::hp_block_reading:
                rt_reading.hp_handle_cache_ = rt_reading.cur_block_->get_buffer().batch_read();
                if (enum_buffer_result_code::success == rt_reading.hp_handle_cache_.result) {
                    read_handle = rt_reading.hp_handle_cache_.next();
                    loop_finished = true;
                    break;
                }
                rt_reading.cur_block_->get_buffer().return_batch_read_chunks(rt_reading.hp_handle_cache_);
                rt_reading.state_ = read_state::next_block_finding;
                break;
            case read_state::next_block_finding: {
#if defined(BQ_LOG_BUFFER_DEBUG)
                assert(rt_reading.cur_group_);
#endif
                const auto next_block_found = rt_try_traverse_to_next_block_in_group(verify_result);
                if (!next_block_found) {
                    rt_reading.state_ = read_state::next_group_finding;
                    break;
                }
#if defined(BQ_LOG_BUFFER_DEBUG)
                assert(rt_reading.cur_block_);
#endif
                if (context_verify_result::seq_pending == verify_result && (rt_reading.version_ == version_)) {
                    rt_reading.traverse_end_block_is_working_ = false;
                } else if (rt_reading.traverse_end_block_is_working_ && rt_reading.traverse_end_block_ == rt_reading.cur_block_) {
                    if (rt_reading.version_ == version_) {
                        rt_reading.state_ = read_state::traversal_completed;
                    } else {
                        rt_try_traverse_to_next_version();
                    }
                } else if (!rt_reading.traverse_end_block_is_working_ && !rt_cache_.mem_optimize_.is_block_marked_removed) {
                    rt_reading.traverse_end_block_is_working_ = true;
                    rt_reading.traverse_end_block_ = rt_reading.cur_block_;
                }

                if (context_verify_result::valid == verify_result
                    && read_state::traversal_completed != rt_reading.state_) {
                    rt_reading.state_ = read_state::hp_block_reading;
                }
                break;
            }
            case read_state::next_group_finding:
                if (!rt_try_traverse_to_next_group()) {
                    rt_reading.state_ = read_state::lp_buffer_reading;
                    if (rt_reading.traverse_end_block_is_working_) {
                        if (rt_reading.traverse_end_block_ == nullptr) {
                            if (rt_reading.version_ == version_) {
                                rt_reading.state_ = read_state::traversal_completed;
                            } else {
                                rt_try_traverse_to_next_version();
                            }
                        }
                    } else {
                        rt_reading.traverse_end_block_is_working_ = true;
                        rt_reading.traverse_end_block_ = nullptr;
                    }
                } else {
                    rt_reading.state_ = read_state::next_block_finding;
                }
                break;
            case read_state::traversal_completed:
                if (rt_reading.cur_block_) {
                    read_handle = rt_reading.cur_block_->get_buffer().read_an_empty_chunk();
                    rt_reading.state_ = read_state::hp_block_reading;
                } else {
                    read_handle = lp_buffer_.read_an_empty_chunk();
                    rt_reading.state_ = read_state::lp_buffer_reading;
                }
                loop_finished = true;
                break;
            default:
                assert(false && "unexpected state!");
                break;
            }
        }
        return read_handle;
    }

    void log_buffer::return_read_chunk_full_impl(const log_buffer_read_handle& handle)
    {
        if (rt_cache_.current_reading_.cur_block_) {
            rt_cache_.current_reading_.cur_block_->get_buffer().return_batch_read_chunks(rt_cache_.current_reading_.hp_handle_cache_);
        } else if (enum_buffer_result_code::success == handle.result) {
            log_buffer_read_handle handle_cpy = handle;
            handle_cpy.data_addr -= sizeof(context_head);
            handle_cpy.data_size += (uint32_t)sizeof(context_head);
            const auto& context = *reinterpret_cast<const context_head*>(handle_cpy.data_addr);
            deregister_seq(context);
            BQ_UNLIKELY_IF(context.is_external_ref_)
            {
                rt_return_oversize_read_chunk(handle_cpy);
            }
            else
            {
                lp_buffer_.return_read_chunk(handle_cpy);
            }
        } else {
            lp_buffer_.return_read_chunk(handle);
        }
    }

#if defined(BQ_JAVA)
    bq::java_buffer_info log_buffer::get_java_buffer_info(JNIEnv* env, const log_buffer_write_handle& handle)
    {
#if defined(BQ_LOG_BUFFER_DEBUG)
        assert((this->id_ == log_tls_info_.get().cur_log_buffer_id_) && "tls cur_log_buffer_ check failed");
#endif
        auto& current_buffer_info = log_tls_info__get_direct().get_buffer_info_directly(this);
        java_buffer_info result;
        result.buffer_array_obj_ = nullptr;
        result.offset_store_ = &current_buffer_info.java_.buffer_offset_;

        BQ_UNLIKELY_IF(current_buffer_info.oversize_target_buffer_)
        {
            if (!current_buffer_info.java_.buffer_obj_for_oversize_buffer_) {
                jobject byte_array_obj = env->NewObjectArray(2, env->FindClass("java/nio/ByteBuffer"), nullptr);
                current_buffer_info.java_.buffer_obj_for_oversize_buffer_ = (jobjectArray)env->NewGlobalRef(byte_array_obj);
                auto offset_obj = bq::platform::create_new_direct_byte_buffer(env, &current_buffer_info.java_.buffer_offset_, sizeof(current_buffer_info.java_.buffer_offset_), false);
                env->SetObjectArrayElement(current_buffer_info.java_.buffer_obj_for_oversize_buffer_, 1, offset_obj);
            }
            auto& over_size_buffer_ref = current_buffer_info.oversize_target_buffer_->buffer_;
            if (current_buffer_info.java_.buffer_addr_oversize != over_size_buffer_ref.get_buffer_addr()
                || current_buffer_info.java_.size_ref_oversize != over_size_buffer_ref.get_block_size() * over_size_buffer_ref.get_total_blocks_count()) {
                current_buffer_info.java_.buffer_addr_oversize = over_size_buffer_ref.get_buffer_addr();
                current_buffer_info.java_.size_ref_oversize = over_size_buffer_ref.get_block_size() * over_size_buffer_ref.get_total_blocks_count();
                env->SetObjectArrayElement(current_buffer_info.java_.buffer_obj_for_oversize_buffer_, 0, bq::platform::create_new_direct_byte_buffer(env, const_cast<uint8_t*>(over_size_buffer_ref.get_buffer_addr()), current_buffer_info.java_.size_ref_oversize, false));
            }
            result.buffer_array_obj_ = current_buffer_info.java_.buffer_obj_for_oversize_buffer_;
            result.buffer_base_addr_ = over_size_buffer_ref.get_buffer_addr();
            *result.offset_store_ = (int32_t)(handle.data_addr - result.buffer_base_addr_);
        }
        else if (current_buffer_info.cur_block_)
        {
            auto& ring_buffer = current_buffer_info.cur_block_->get_buffer();
            if (!current_buffer_info.java_.buffer_obj_for_hp_buffer_) {
                jobject byte_array_obj = env->NewObjectArray(2, env->FindClass("java/nio/ByteBuffer"), nullptr);
                current_buffer_info.java_.buffer_obj_for_hp_buffer_ = (jobjectArray)env->NewGlobalRef(byte_array_obj);
                auto offset_obj = bq::platform::create_new_direct_byte_buffer(env, &current_buffer_info.java_.buffer_offset_, sizeof(current_buffer_info.java_.buffer_offset_), false);
                env->SetObjectArrayElement(current_buffer_info.java_.buffer_obj_for_hp_buffer_, 1, offset_obj);
            }
            if (current_buffer_info.java_.buffer_ref_block_ != current_buffer_info.cur_block_) {
                env->SetObjectArrayElement(current_buffer_info.java_.buffer_obj_for_hp_buffer_, 0, bq::platform::create_new_direct_byte_buffer(env, const_cast<uint8_t*>(ring_buffer.get_buffer_addr()), ring_buffer.get_block_size() * ring_buffer.get_total_blocks_count(), false));
                current_buffer_info.java_.buffer_ref_block_ = current_buffer_info.cur_block_;
            }
            result.buffer_array_obj_ = current_buffer_info.java_.buffer_obj_for_hp_buffer_;
            result.buffer_base_addr_ = ring_buffer.get_buffer_addr();
            *result.offset_store_ = (int32_t)(handle.data_addr - result.buffer_base_addr_);
        }
        else
        {
            if (!current_buffer_info.java_.buffer_obj_for_lp_buffer_) {
                jobject byte_array_obj = env->NewObjectArray(2, env->FindClass("java/nio/ByteBuffer"), nullptr);
                current_buffer_info.java_.buffer_obj_for_lp_buffer_ = (jobjectArray)env->NewGlobalRef(byte_array_obj);
                env->SetObjectArrayElement(current_buffer_info.java_.buffer_obj_for_lp_buffer_, 0, bq::platform::create_new_direct_byte_buffer(env, const_cast<uint8_t*>(lp_buffer_.get_buffer_addr()), lp_buffer_.get_block_size() * lp_buffer_.get_total_blocks_count(), false));
                env->SetObjectArrayElement(current_buffer_info.java_.buffer_obj_for_lp_buffer_, 1, bq::platform::create_new_direct_byte_buffer(env, &current_buffer_info.java_.buffer_offset_, sizeof(current_buffer_info.java_.buffer_offset_), false));
            }
            result.buffer_array_obj_ = current_buffer_info.java_.buffer_obj_for_lp_buffer_;
            result.buffer_base_addr_ = lp_buffer_.get_buffer_addr();
            *result.offset_store_ = (int32_t)(handle.data_addr - result.buffer_base_addr_);
        }
        return result;
    }
#endif

    bq::block_node_head* log_buffer::alloc_new_hp_block()
    {
        log_tls_buffer_info& tls_buffer_info = log_tls_info__get_direct().get_buffer_info_directly(this);
        block_misc_data misc_data;
        memset(&misc_data, 0, sizeof(misc_data));
        misc_data.context_.set_tls_info(&tls_buffer_info);
        misc_data.context_.version_ = version_;
        misc_data.context_.is_thread_finished_ = false;
        misc_data.context_.seq_ = tls_buffer_info.wt_data_.current_write_seq_++;
        misc_data.thread_info_ = get_log_thread_info();
        auto new_node = hp_buffer_.alloc_new_block(&misc_data, sizeof(block_misc_data));
        if (hp_buffer_max_alloc_size_ == UINT32_MAX) {
            hp_buffer_max_alloc_size_ = new_node->get_buffer().get_max_alloc_size();
        }
        // keeps first-touch page faults off the producer's hot path
        new_node->get_buffer().prefault();
        return new_node;
    }

    bq::block_node_head* log_buffer::ensure_fast_hp_block(log_tls_buffer_info& tls_buffer_info)
    {
        block_node_head* block_cache = tls_buffer_info.cur_block_;
        BQ_UNLIKELY_IF(!block_cache)
        {
            set_cur_block(tls_buffer_info, alloc_new_hp_block());
        }
        else BQ_UNLIKELY_IF(is_block_need_reallocate(block_cache))
        {
            mark_block_removed(block_cache, true);
            set_cur_block(tls_buffer_info, alloc_new_hp_block());
        }
        return tls_buffer_info.cur_block_;
    }

    log_buffer::context_verify_result log_buffer::verify_context(const context_head& context)
    {
        if (context.version_ == rt_cache_.current_reading_.version_) {
            // This is the most common scenario.
            BQ_LIKELY_IF(context.version_ == version_)
            {
                // for new data
                auto expected_seq = context.get_tls_info()->rt_data_.current_read_seq_;
                if (context.seq_ == expected_seq) {
                    return context_verify_result::valid;
                }
                assert((context.seq_ > expected_seq) && "seq_invalid only occurs when recovering");
                return context_verify_result::seq_pending;
            }
            else
            {
                // for recovering
                auto& recovery_map = rt_cache_.current_reading_.recovery_records_[static_cast<uint16_t>(version_ - 1 - context.version_)];
                auto iter = recovery_map.find(context.get_tls_info());
                if (iter == recovery_map.end()) {
                    // Orphan chunk (e.g. oversize chunk committed without its LP parent) has no recovery record.
                    return context_verify_result::seq_invalid;
                }
                auto expected_seq = iter->value();
                if (context.seq_ == expected_seq) {
                    return context_verify_result::valid;
                }
                return context.seq_ < expected_seq ? context_verify_result::seq_invalid : context_verify_result::seq_pending;
            }
        } else if (!is_version_valid(context.version_)) {
            // need discard.
            return context_verify_result::version_invalid;
        }
        return context_verify_result::version_pending;
    }

    log_buffer::context_verify_result log_buffer::verify_oversize_context(const log_buffer::context_head& parent_context, const log_buffer::context_head& oversize_context)
    {
        BQ_LIKELY_IF(parent_context.version_ == oversize_context.version_)
        {
            if (parent_context.seq_ == oversize_context.seq_) {
                return context_verify_result::valid;
            } else if (parent_context.seq_ < oversize_context.seq_) {
                return context_verify_result::seq_pending;
            } else {
                assert(parent_context.version_ != version_ && "seq_invalid only occurs when recovering");
                return context_verify_result::seq_invalid;
            }
        }
        else if (static_cast<int16_t>(static_cast<uint16_t>(oversize_context.version_ - parent_context.version_)) > 0)
        {
            BQ_UNLIKELY_IF(!is_version_valid(oversize_context.version_))
            {
                return context_verify_result::version_invalid;
            }
            else
            {
                return context_verify_result::version_pending;
            }
        }
        else
        {
            return context_verify_result::version_invalid;
        }
    }

    void log_buffer::deregister_seq(const context_head& context)
    {
#if defined(BQ_LOG_BUFFER_DEBUG)
        assert(context.version_ == rt_cache_.current_reading_.version_ && "invalid deregister_version");
#endif
        if (context.version_ == version_) {
            // for new data
            if (context.is_thread_finished_) {
                bq::util::aligned_delete(context.get_tls_info());
            } else {
                ++context.get_tls_info()->rt_data_.current_read_seq_;
            }
        } else {
            // for recovering data
            const uint16_t version_idx = static_cast<uint16_t>(version_ - 1 - context.version_);
            auto& recover_map = rt_cache_.current_reading_.recovery_records_[version_idx];
            auto iter = recover_map.find(context.get_tls_info());
#if defined(BQ_LOG_BUFFER_DEBUG)
            assert((iter != recover_map.end()) && "unregister none exist seq");
#endif
            if (iter != recover_map.end()) {
                ++iter->value();
                ++rt_cache_.current_reading_.recovery_replayed_counts_[version_idx];
            }
#if defined(BQ_UNIT_TEST)
            // In unit tests, recovery happens in the same process, so the pointer is valid and safe to delete.
            if (context.is_thread_finished_) {
                bq::util::aligned_delete(context.get_tls_info());
            }
#endif
        }
        refresh_traverse_end_mark();
    }

    bool log_buffer::rt_read_from_lp_buffer(log_buffer_read_handle& out_handle)
    {
        while (true) {
            auto read_handle = lp_buffer_.read_chunk();
            if (enum_buffer_result_code::success == read_handle.result) {
                const auto& context = *reinterpret_cast<const context_head*>(read_handle.data_addr);
                auto verify_result = verify_context(context);
                switch (verify_result) {
                case context_verify_result::valid:
                    BQ_LIKELY_IF(!context.is_thread_finished_)
                    {
                        BQ_LIKELY_IF(!context.is_external_ref_)
                        {
                            out_handle = read_handle;
                            return true;
                        }
                        else
                        {
                            decltype(read_handle) oversize_handle;
                            if (rt_read_oversize_chunk(read_handle, oversize_handle)) {
                                out_handle = oversize_handle;
                                return true;
                            }
                        }
                    }
                    deregister_seq(context);
                    lp_buffer_.return_read_chunk(read_handle);
                    break;
                case context_verify_result::version_invalid:
                case context_verify_result::seq_invalid:
                    lp_buffer_.return_read_chunk(read_handle);
                    break;
                case context_verify_result::version_pending:
                case context_verify_result::seq_pending:
                    lp_buffer_.discard_read_chunk(read_handle);
                    return false;
                default:
                    break;
                }
            } else {
                lp_buffer_.return_read_chunk(read_handle);
                return false;
            }
        }
    }

    bool log_buffer::rt_try_traverse_to_next_block_in_group(context_verify_result& out_verify_result)
    {
        auto& mem_opt = rt_cache_.mem_optimize_;
        auto& rt_reading = rt_cache_.current_reading_;
        bool is_cur_block_in_group = rt_reading.cur_group_.value().is_range_include(rt_reading.cur_block_);
        // Find new block
        block_node_head* next_block = is_cur_block_in_group
            ? rt_reading.cur_group_.value().get_data_head().used_.next(rt_reading.cur_block_)
            : rt_reading.cur_group_.value().get_data_head().used_.first();
        if (!next_block) {
            next_block = rt_reading.cur_group_.value().get_data_head().stage_.pop();
            if (next_block) {
                rt_reading.cur_group_.value().get_data_head().used_.push_after_thread_unsafe(is_cur_block_in_group ? rt_reading.cur_block_ : nullptr, next_block);
            }
        }

        if (next_block) {
            assert(next_block != rt_reading.cur_block_);
        }

        // Process traversed block
        bool block_removed = false;
#if defined(BQ_LOG_BUFFER_DEBUG)
        if (is_cur_block_in_group) {
            assert(rt_reading.cur_group_.value().get_data_head().used_.is_include(rt_reading.cur_block_));
        }
#endif
        if (is_cur_block_in_group) {
            if (mem_opt.is_block_marked_removed) {
                if (context_verify_result::valid == mem_opt.verify_result) {
                    const auto& context = rt_reading.cur_block_->get_misc_data<block_misc_data>().context_;
                    deregister_seq(context);
                }
                // remove it
                if (rt_reading.cur_group_.value().is_range_include(rt_reading.last_block_)) {
                    hp_buffer_.recycle_block_thread_unsafe(rt_reading.cur_group_, rt_reading.last_block_, rt_reading.cur_block_);
                } else {
                    hp_buffer_.recycle_block_thread_unsafe(rt_reading.cur_group_, nullptr, rt_reading.cur_block_);
                }
                block_removed = true;
            } else {
                ++mem_opt.cur_group_using_blocks_num_;
            }
        }
#if defined(BQ_LOG_BUFFER_DEBUG)
        assert(mem_opt.cur_group_using_blocks_num_ <= hp_buffer_.get_max_block_count_per_group());
#endif
        if ((!block_removed && is_cur_block_in_group) || rt_reading.cur_block_ == nullptr) {
            rt_reading.last_block_ = rt_reading.cur_block_;
        }

        // Verify and prepare for next block
        if (next_block) {
            auto& context = next_block->get_misc_data<block_misc_data>().context_;
            out_verify_result = verify_context(context);
            mem_opt.is_block_marked_removed = (out_verify_result == context_verify_result::valid && (is_block_removed(next_block) || (context.version_ != version_)))
                || out_verify_result == context_verify_result::version_invalid
                || out_verify_result == context_verify_result::seq_invalid;
            mem_opt.verify_result = out_verify_result;
            if (mem_opt.left_holes_num_ > 0) {
                mark_block_need_reallocate(next_block, true);
                --mem_opt.left_holes_num_;
            }
            rt_reading.cur_block_ = next_block;
            return true;
        } else {
            if (block_removed) {
                rt_reading.cur_block_ = rt_reading.last_block_;
            }
            mem_opt.is_block_marked_removed = false;
            mem_opt.verify_result = context_verify_result::version_invalid;
        }
        return false;
    }

    bool log_buffer::rt_try_traverse_to_next_group()
    {
        auto& mem_opt = rt_cache_.mem_optimize_;
        auto& rt_reading = rt_cache_.current_reading_;
        auto next_group = rt_reading.cur_group_
            ? hp_buffer_.next(rt_reading.cur_group_, group_list::lock_type::no_lock)
            : hp_buffer_.first(group_list::lock_type::no_lock);
        bool group_removed = false;
        if (mem_opt.cur_group_using_blocks_num_ == 0 && rt_reading.cur_group_) {
            // try lock
            group_list::iterator current_lock_iterator;
            if (rt_reading.last_group_) {
                current_lock_iterator = hp_buffer_.next(rt_reading.last_group_, group_list::lock_type::write_lock);
            } else {
                // must lock from head, because new group node is inserted after head pointer from other threads.
                while (current_lock_iterator != rt_reading.cur_group_) {
                    current_lock_iterator = static_cast<bool>(current_lock_iterator)
                        ? hp_buffer_.next(current_lock_iterator, group_list::lock_type::write_lock)
                        : hp_buffer_.first(group_list::lock_type::write_lock);
                    if (!current_lock_iterator) {
                        assert(false && "try lock removing group from head failed");
                    }
                }
            }
            assert(current_lock_iterator == rt_reading.cur_group_ && "try lock removing group failed");
            if ((!current_lock_iterator.value().get_data_head().used_.first())
                && (!current_lock_iterator.value().get_data_head().stage_.first())) {
#ifdef BQ_UNIT_TEST
                uint16_t free_blocks = 0;
                auto free_block_iter = current_lock_iterator.value().get_data_head().free_.first();
                while (free_block_iter) {
                    ++free_blocks;
                    free_block_iter = current_lock_iterator.value().get_data_head().free_.next(free_block_iter);
                }
                if (free_blocks != hp_buffer_.get_max_block_count_per_group()) {
                    bq::util::log_device_console(bq::log_level::error, "free list:");
                    current_lock_iterator.value().get_data_head().free_.debug_output();
                    bq::util::log_device_console(bq::log_level::error, "used list:");
                    current_lock_iterator.value().get_data_head().used_.debug_output();
                    bq::util::log_device_console(bq::log_level::error, "stage list:");
                    current_lock_iterator.value().get_data_head().stage_.debug_output();
                    assert(false && "all blocks should be free when group is removed");
                }
#endif
                // remove it
                group_removed = true;
                assert(!rt_reading.cur_group_.value().is_range_include(rt_reading.last_block_));
                hp_buffer_.delete_and_unlock_thread_unsafe(current_lock_iterator);
            } else {
                // unlock
                hp_buffer_.next(current_lock_iterator, group_list::lock_type::no_lock);
            }
        }
        if (rt_reading.cur_group_ && !group_removed) {
            mem_opt.left_holes_num_ += static_cast<uint32_t>(hp_buffer_.get_max_block_count_per_group() - mem_opt.cur_group_using_blocks_num_);
        }
        mem_opt.cur_group_using_blocks_num_ = 0;
        if (!group_removed) {
            rt_reading.last_group_ = rt_reading.cur_group_;
        }
        if (!next_group) {
            mem_opt.left_holes_num_ = 0;
            rt_reading.cur_block_ = nullptr;
            rt_reading.last_block_ = nullptr;
        }
        rt_reading.cur_group_ = next_group;
        return next_group;
    }

    void log_buffer::rt_try_traverse_to_next_version()
    {
        auto& rt_reading = rt_cache_.current_reading_;
        const uint16_t version_idx = static_cast<uint16_t>(version_ - 1 - rt_reading.version_);
        // the reader leaves this version for good: whatever was found but not replayed is lost
        const uint32_t found = rt_reading.recovery_found_counts_[version_idx];
        const uint32_t replayed = rt_reading.recovery_replayed_counts_[version_idx];
        if (replayed < found) {
            bq::util::log_device_console(bq::log_level::error, "recovery of version %" PRIu16 " ended with %" PRIu32 " of %" PRIu32 " contexts not replayed, their logs are lost, log_name:%s",
                rt_reading.version_, found - replayed, found, config_.log_name.c_str());
        }
        rt_reading.recovery_found_counts_[version_idx] = 0;
        rt_reading.recovery_replayed_counts_[version_idx] = 0;
        auto& recover_map = rt_reading.recovery_records_[version_idx];
        recover_map.clear();
#ifdef BQ_UNIT_TEST
        rt_cache_.current_reading_.recovery_seq_records_[version_idx].clear();
#endif
        ++rt_reading.version_;
        rt_reading.is_in_recovery_reading_ = (rt_reading.version_ != version_);
    }

    void log_buffer::refresh_traverse_end_mark()
    {
        auto& rt_reading = rt_cache_.current_reading_;
        if (rt_cache_.mem_optimize_.is_block_marked_removed && rt_reading.cur_block_) {
            rt_reading.traverse_end_block_is_working_ = false;
        } else {
            rt_reading.traverse_end_block_is_working_ = true;
            rt_reading.traverse_end_block_ = rt_reading.cur_block_;
        }
        if (rt_reading.last_block_ == rt_reading.cur_block_) {
            assert(!rt_reading.last_block_);
        }
    }

    log_buffer_write_handle log_buffer::wt_alloc_oversize_write_chunk(uint32_t size, uint64_t current_epoch_ms)
    {
        auto& tls_buffer = log_tls_info__get_direct().get_buffer_info(this);
        if (tls_buffer.cur_block_) {
            mark_block_removed(tls_buffer.cur_block_, true); // mark removed;
            set_cur_block(tls_buffer, nullptr);
        }
        auto parent_result = lp_buffer_.alloc_write_chunk(sizeof(context_head));
        if (enum_buffer_result_code::success != parent_result.result) {
            // TODO: Even log_memory_policy::auto_expand_when_full is enabled,
            // allocation may still failed by "not enough space" error when
            // allocating oversize chunk.
            if ((config_.policy == log_memory_policy::auto_expand_when_full
                    || config_.policy == log_memory_policy::block_when_full)
                && parent_result.result == enum_buffer_result_code::err_not_enough_space) {
                parent_result.result = enum_buffer_result_code::err_wait_and_retry;
            }
            if (tls_buffer.fast_mode_) {
                set_cur_block(tls_buffer, alloc_new_hp_block());
            }
            return parent_result;
        }
        auto* parent_context = reinterpret_cast<context_head*>(parent_result.data_addr);
        parent_context->version_ = version_;
        parent_context->is_thread_finished_ = false;
        parent_context->seq_ = tls_buffer.wt_data_.current_write_seq_++;
        parent_context->is_external_ref_ = true;
        parent_context->set_tls_info(&tls_buffer);

        decltype(parent_result) over_size_handle;
        // try to find in existing oversize buffer
        {
            bq::platform::scoped_spin_lock_read_crazy r_lock(temprorary_oversize_buffer_.array_lock_);
            for (auto& over_size_buffer : temprorary_oversize_buffer_.buffers_array_) {
                if (over_size_buffer->is_thread_finished_) {
                    continue;
                }
                const auto& oversize_buffer_context = over_size_buffer->buffer_.get_misc_data<context_head>();
                if (oversize_buffer_context.version_ != parent_context->version_
                    || oversize_buffer_context.get_tls_info() != parent_context->get_tls_info()) {
                    continue;
                }
                over_size_buffer->buffer_lock_.read_lock();
                over_size_handle = over_size_buffer->buffer_.alloc_write_chunk(size + static_cast<uint32_t>(sizeof(context_head)));
                if (enum_buffer_result_code::success == over_size_handle.result) {
                    over_size_buffer->last_used_epoch_ms_ = current_epoch_ms;
                    tls_buffer.oversize_target_buffer_ = over_size_buffer.operator->();
                    break;
                }
                over_size_buffer->buffer_lock_.read_unlock();
            }
        }
        // try to alloc a new oversize buffer
        if (enum_buffer_result_code::success != over_size_handle.result) {
            uint32_t default_buffer_size = (size < (UINT32_MAX >> 1)) ? (size << 1) : UINT32_MAX;
            bq::string abs_recovery_file_path;
            if (config_.need_recovery && config_.storage) {
                auto new_index = current_oversize_buffer_index_.add_fetch(1, bq::platform::memory_order::relaxed);
                abs_recovery_file_path = config_.storage->os_path(new_index);
            }
            bq::platform::scoped_spin_lock_write_crazy w_lock(temprorary_oversize_buffer_.array_lock_);
            temprorary_oversize_buffer_.buffers_array_.emplace_back(bq::make_unique<oversize_buffer_obj_def>(default_buffer_size, abs_recovery_file_path, true));
            auto& new_buffer = *(temprorary_oversize_buffer_.buffers_array_.end() - 1);
            // Defensive: if the oversize_buffer's mmap failed AND its heap fallback
            // also returned null (real OOM, or test_inject::set_normal_buffer_alloc_fail),
            // its data() is null. Calling alloc_write_chunk would dereference a null
            // siso_ring_buffer base and segv. Bail out before touching the buffer.
            if (!new_buffer->buffer_.is_valid()) {
                temprorary_oversize_buffer_.buffers_array_.pop_back();
                // over_size_handle.result stays != success → falls through to the
                // unified failure path below.
            } else {
                new_buffer->buffer_lock_.read_lock();
                auto& oversize_buffer_context = new_buffer->buffer_.get_misc_data<context_head>();
                oversize_buffer_context.version_ = version_;
                oversize_buffer_context.is_thread_finished_ = false;
                oversize_buffer_context.seq_ = UINT32_MAX;
                oversize_buffer_context.is_external_ref_ = true;
                oversize_buffer_context.set_tls_info(&tls_buffer);
                over_size_handle = new_buffer->buffer_.alloc_write_chunk(size + static_cast<uint32_t>(sizeof(context_head)));
                if (enum_buffer_result_code::success == over_size_handle.result) {
                    new_buffer->last_used_epoch_ms_ = current_epoch_ms;
                    tls_buffer.oversize_target_buffer_ = new_buffer.operator->();
                } else {
                    // Theoretically unreachable: a brand-new siso_ring_buffer sized at
                    // (size << 1) should always fit `size + sizeof(context_head)`.
                    // But never assert here in production - earlier this was an
                    // assert(success) that abort()ed when oversize_buffer's heap
                    // fallback gave a degenerate buffer. Keep the bail-out path and
                    // let the producer drop the entry instead.
                    new_buffer->buffer_lock_.read_unlock();
                    temprorary_oversize_buffer_.buffers_array_.pop_back();
                }
            }
        }

        if (enum_buffer_result_code::success != over_size_handle.result) {
            // Both "find existing" and "alloc new" failed, typically a full disk: commit the parent as
            // version_invalid with the seq rolled back so the reader skips it, and drop instead of retry.
            --tls_buffer.wt_data_.current_write_seq_;
            parent_context->version_ = invalid_recovery_version();
            lp_buffer_.commit_write_chunk(parent_result);
            log_buffer_write_handle fail;
            fail.result = enum_buffer_result_code::err_io_failure_drop;
            if (tls_buffer.fast_mode_) {
                set_cur_block(tls_buffer, alloc_new_hp_block());
            }
            return fail;
        }

        auto* oversize_context = reinterpret_cast<context_head*>(over_size_handle.data_addr);
        oversize_context->version_ = version_;
        oversize_context->is_thread_finished_ = false;
        oversize_context->seq_ = parent_context->seq_;
        oversize_context->is_external_ref_ = true;
        oversize_context->set_tls_info(&tls_buffer);
        over_size_handle.data_addr += sizeof(context_head);
        tls_buffer.oversize_parent_handle_ = parent_result;
        return over_size_handle;
    }

    void log_buffer::wt_commit_oversize_write_chunk(const log_buffer_write_handle& oversize_handle)
    {
        auto& tls_buffer_info = log_tls_info__get_direct().get_buffer_info_directly(this);
        tls_buffer_info.oversize_target_buffer_->buffer_.commit_write_chunk(oversize_handle);
        tls_buffer_info.oversize_target_buffer_->buffer_lock_.read_unlock();
        tls_buffer_info.oversize_target_buffer_ = nullptr;
        lp_buffer_.commit_write_chunk(tls_buffer_info.oversize_parent_handle_);
        if (tls_buffer_info.fast_mode_) {
            set_cur_block(tls_buffer_info, alloc_new_hp_block());
        }
    }

    BQ_TLS_NON_POD(log_buffer_read_handle, rt_oversize_parent_handle_)
    BQ_TLS void* rt_oversize_target_buffer_;
    bool log_buffer::rt_read_oversize_chunk(const log_buffer_read_handle& parent_handle, log_buffer_read_handle& out_oversize_handle)
    {
        rt_oversize_parent_handle_.get() = parent_handle;
        const auto& parent_context = *reinterpret_cast<const context_head*>(parent_handle.data_addr);
        bq::platform::scoped_spin_lock_read_crazy r_lock(temprorary_oversize_buffer_.array_lock_);
        for (auto& buffer : temprorary_oversize_buffer_.buffers_array_) {
            const auto& oversize_buffer_context = buffer->buffer_.get_misc_data<context_head>();
            if (oversize_buffer_context.version_ != parent_context.version_
                || oversize_buffer_context.get_tls_info() != parent_context.get_tls_info()) {
                continue;
            }
            bool read_done = false;
            while (!read_done) {
                auto read_handle = buffer->buffer_.read_chunk();
                if (enum_buffer_result_code::success == read_handle.result) {
                    const auto& oversize_context = *reinterpret_cast<const context_head*>(read_handle.data_addr);
                    auto verify_result = verify_oversize_context(parent_context, oversize_context);
                    switch (verify_result) {
                    case bq::log_buffer::context_verify_result::valid:
                        rt_oversize_target_buffer_ = buffer.operator->();
                        out_oversize_handle = read_handle;
                        return true;
                    case bq::log_buffer::context_verify_result::version_invalid:
                    case bq::log_buffer::context_verify_result::seq_invalid:
                        buffer->buffer_.return_read_chunk(read_handle);
                        break;
                    case bq::log_buffer::context_verify_result::version_pending:
                    case bq::log_buffer::context_verify_result::seq_pending:
                        buffer->buffer_.discard_read_chunk(read_handle);
                        read_done = true;
                        break;
                    default:
                        assert(false && "unexpected context verify result in rt_read_oversize_chunk");
                        break;
                    }
                } else {
                    buffer->buffer_.return_read_chunk(read_handle);
                    read_done = true;
                }
            }
        }
        assert(parent_context.version_ != version_); // data missing only occurs when recovering data.
        bq::util::log_device_console(bq::log_level::warning, "over size data losing detected in recovering log data, version:%" PRIu16 ", seq:%" PRIu32, parent_context.version_, parent_context.seq_);
        return false;
    }

    void log_buffer::rt_return_oversize_read_chunk(const log_buffer_read_handle& oversize_handle)
    {
        auto oversize_buffer = ((oversize_buffer_obj_def*)rt_oversize_target_buffer_);
        oversize_buffer->buffer_.return_read_chunk(oversize_handle);
        lp_buffer_.return_read_chunk(rt_oversize_parent_handle_.get());
    }

    void log_buffer::rt_recycle_oversize_buffers()
    {
        BQ_LIKELY_IF(temprorary_oversize_buffer_.buffers_array_.is_empty())
        {
            return;
        }
        auto current_epoch_ms = bq::platform::high_performance_epoch_ms();
        bool need_recycle = false;
        {
            bq::platform::scoped_try_spin_lock_read_crazy array_read_try_lock(temprorary_oversize_buffer_.array_lock_);
            if (array_read_try_lock.owns_lock()) {
                for (auto iter = temprorary_oversize_buffer_.buffers_array_.begin(); iter != temprorary_oversize_buffer_.buffers_array_.end(); ++iter) {
                    auto& oversize_buffer = *iter;
                    if (current_epoch_ms >= oversize_buffer->last_used_epoch_ms_ + OVERSIZE_BUFFER_RECYCLE_INTERVAL_MS) {
                        need_recycle = true;
                        break;
                    }
                }
            }
        }

        if (need_recycle) {
            bq::platform::scoped_try_spin_lock_write_crazy array_write_try_lock(temprorary_oversize_buffer_.array_lock_);
            if (array_write_try_lock.owns_lock()) {
                for (size_t i = temprorary_oversize_buffer_.buffers_array_.size(); i > 0; --i) {
                    auto index = i - 1;
                    // Skip if this buffer is currently being referenced to avoid dangling pointer
                    if (rt_oversize_target_buffer_ == temprorary_oversize_buffer_.buffers_array_[index].operator->()) {
                        continue;
                    }
                    auto& oversize_buffer = *temprorary_oversize_buffer_.buffers_array_[index];
                    bool is_empty = false;
                    {
                        bq::platform::scoped_try_spin_lock_write_crazy buffer_write_try_lock(oversize_buffer.buffer_lock_);

                        if (buffer_write_try_lock.owns_lock()) {
                            bool loop_finished = false;
                            while (!loop_finished) {
                                auto read_handle = oversize_buffer.buffer_.read_chunk();
                                if (read_handle.result == enum_buffer_result_code::err_empty_log_buffer) {
                                    oversize_buffer.buffer_.return_read_chunk(read_handle);
                                    is_empty = true;
                                    loop_finished = true;
                                    break;
                                } else if (read_handle.result == enum_buffer_result_code::success) {
                                    const auto& context = *reinterpret_cast<const context_head*>(read_handle.data_addr);
                                    const auto& oversize_buffer_context = oversize_buffer.buffer_.get_misc_data<context_head>();
                                    auto verify_result = (context.version_ != oversize_buffer_context.version_)
                                        ? context_verify_result::version_invalid
                                        : verify_context(context);
                                    switch (verify_result) {
                                    case bq::log_buffer::context_verify_result::valid:
                                    case bq::log_buffer::context_verify_result::version_pending:
                                    case bq::log_buffer::context_verify_result::seq_pending:
                                        oversize_buffer.buffer_.discard_read_chunk(read_handle);
                                        loop_finished = true;
                                        break;
                                    case bq::log_buffer::context_verify_result::version_invalid:
                                    case bq::log_buffer::context_verify_result::seq_invalid:
                                        oversize_buffer.buffer_.return_read_chunk(read_handle);
                                        break;
                                    default:
                                        assert(false && "unexpected context verify result in rt_read_oversize_chunk");
                                        break;
                                    }
                                } else {
                                    assert(false && "impossible oversize buffer read result");
                                    break;
                                }
                            }
                        }
                    }
                    if (is_empty) {
                        bq::string abs_mmap_file_path = temprorary_oversize_buffer_.buffers_array_[index]->buffer_.get_mmap_file_path();
                        temprorary_oversize_buffer_.buffers_array_.erase_replace(temprorary_oversize_buffer_.buffers_array_.begin() + static_cast<ptrdiff_t>(index));
                        if (config_.storage && !abs_mmap_file_path.is_empty() && bq::file_manager::is_file(abs_mmap_file_path)) {
                            config_.storage->remove(abs_mmap_file_path);
                        }
                    }
                }
            }
        }
    }

#if defined(BQ_UNIT_TEST)
    const log_buffer::log_tls_buffer_info& log_buffer::get_buffer_info_for_this_thread() const
    {
        return log_tls_info__get_direct().get_buffer_info(this);
    }
#endif

    void log_buffer::discard_recovery_data()
    {
        // LP: re-init in place, the backing file stays but all cursors and the
        // misc area (saved_version_ / saved_run_serial_) are reset
        lp_buffer_.discard_recovered_data();
        // HP: groups were already recovered from their mmap files, so the files
        // cannot be deleted; invalidating every used/stage block's context
        // makes the reader recycle them through the regular version_invalid path
        const uint16_t invalid_version = invalid_recovery_version();
        auto group = hp_buffer_.first(group_list::lock_type::no_lock);
        while (group) {
            block_node_head* block = group.value().get_data_head().used_.first();
            while (block) {
                block->get_misc_data<block_misc_data>().context_.version_ = invalid_version;
                block = group.value().get_data_head().used_.next(block);
            }
            block = group.value().get_data_head().stage_.first();
            while (block) {
                block->get_misc_data<block_misc_data>().context_.version_ = invalid_version;
                block = group.value().get_data_head().stage_.next(block);
            }
            group = hp_buffer_.next(group, group_list::lock_type::no_lock);
        }
        // OS (oversize) files are not mapped yet at this point, they can simply
        // be removed. lp.mmap / hp files are currently mapped, they stay (their
        // contents are neutralized above / by the LP re-init). The instance-level
        // meta records of a stale run are handled by meta_registry's expired-file
        // cleanup at the next enable_meta_records.
        if (config_.storage) {
            config_.storage->remove(config_.storage->os_dir());
        }
    }

    /**
     * @brief Fixes mmap data errors by invalidating data with the same version as the current run.
     *
     * Although both lp_buffer_ and hp_buffer_ have their own mmap recovery error correction capabilities,
     * log_buffer needs to handle some logical layer error corrections itself. This function primarily
     * addresses mmap saved data errors where data with the same version as the current run appears.
     * Such data needs to be invalidated.
     */
    void log_buffer::prepare_and_fix_recovery_data()
    {
        for (uint32_t i = 0; i < MAX_RECOVERY_VERSION_RANGE; ++i) {
            rt_cache_.current_reading_.recovery_records_.push_back(decltype(rt_cache_.current_reading_.recovery_records_)::value_type());
            rt_cache_.current_reading_.recovery_found_counts_.push_back(0u);
            rt_cache_.current_reading_.recovery_replayed_counts_.push_back(0u);
#ifdef BQ_UNIT_TEST
            rt_cache_.current_reading_.recovery_seq_records_.push_back(decltype(rt_cache_.current_reading_.recovery_seq_records_)::value_type());
#endif
        }
        lp_buffer_.set_thread_check_enable(false);
        lp_buffer_.data_traverse([](uint8_t* data, uint32_t size, void* user_data) {
            (void)size;
            log_buffer& buffer = *reinterpret_cast<log_buffer*>(user_data);
            context_head& context = *reinterpret_cast<context_head*>(data);
            if (context.version_ == buffer.version_) {
#ifdef BQ_UNIT_TEST
                bq::util::log_device_console(bq::log_level::error, "fix invalid log data in lp_buffer when recovering, version:%" PRIu16 ", seq:%" PRIu32, context.version_, context.seq_);
#endif
                context.version_ = invalid_recovery_version_for(buffer.get_version()); // mark unrecoverable
            } else if (static_cast<uint16_t>(buffer.version_ - 1 - context.version_) < MAX_RECOVERY_VERSION_RANGE) {
                auto& recovery_map = buffer.rt_cache_.current_reading_.recovery_records_[static_cast<uint16_t>(buffer.version_ - 1 - context.version_)];
                ++buffer.rt_cache_.current_reading_.recovery_found_counts_[static_cast<uint16_t>(buffer.version_ - 1 - context.version_)];
                auto iter = recovery_map.find(context.get_tls_info());
                if (iter == recovery_map.end()) {
                    recovery_map[context.get_tls_info()] = context.seq_;
                } else {
                    iter->value() = bq::min_value(iter->value(), context.seq_);
                }
#ifdef BQ_UNIT_TEST
                auto& seq_map = buffer.rt_cache_.current_reading_.recovery_seq_records_[static_cast<uint16_t>(buffer.version_ - 1 - context.version_)];
                auto seq_iter = seq_map.find(context.get_tls_info());
                if (seq_iter == seq_map.end()) {
                    seq_map[context.get_tls_info()] = bq::hash_map<uint32_t, uint16_t>();
                }
                seq_map[context.get_tls_info()][context.seq_]++;
#endif
            }
        },
            this);
        lp_buffer_.set_thread_check_enable(true);

        auto group = hp_buffer_.first(group_list::lock_type::no_lock);
        while (group) {
            auto block = group.value().get_data_head().used_.first();
            while (block) {
                auto& context = block->get_misc_data<block_misc_data>().context_;
                if (context.version_ == version_) {
#ifdef BQ_UNIT_TEST
                    bq::util::log_device_console(bq::log_level::error, "fix invalid log data in hp_buffer used list when recovering, version:%" PRIu16 ", seq:%" PRIu32, context.version_, context.seq_);
#endif
                    context.version_ = invalid_recovery_version(); // mark unrecoverable
                } else if (static_cast<uint16_t>(version_ - 1 - context.version_) < MAX_RECOVERY_VERSION_RANGE) {
                    auto& recovery_map = rt_cache_.current_reading_.recovery_records_[static_cast<uint16_t>(version_ - 1 - context.version_)];
                    ++rt_cache_.current_reading_.recovery_found_counts_[static_cast<uint16_t>(version_ - 1 - context.version_)];
                    auto iter = recovery_map.find(context.get_tls_info());
                    if (iter == recovery_map.end()) {
                        recovery_map[context.get_tls_info()] = context.seq_;
                    } else {
                        iter->value() = bq::min_value(iter->value(), context.seq_);
                    }
#ifdef BQ_UNIT_TEST
                    auto& seq_map = rt_cache_.current_reading_.recovery_seq_records_[static_cast<uint16_t>(version_ - 1 - context.version_)];
                    auto seq_iter = seq_map.find(context.get_tls_info());
                    if (seq_iter == seq_map.end()) {
                        seq_map[context.get_tls_info()] = bq::hash_map<uint32_t, uint16_t>();
                    }
                    seq_map[context.get_tls_info()][context.seq_]++;
#endif
                }
                block = group.value().get_data_head().used_.next(block);
            }
            block = group.value().get_data_head().stage_.first();
            while (block) {
                auto& context = block->get_misc_data<block_misc_data>().context_;
                if (context.version_ == version_) {
#ifdef BQ_UNIT_TEST
                    bq::util::log_device_console(bq::log_level::error, "fix invalid log data in hp_buffer stage list when recovering, version:%" PRIu16 ", seq:%" PRIu32, context.version_, context.seq_);
#endif
                    context.version_ = invalid_recovery_version(); // mark unrecoverable
                } else if (static_cast<uint16_t>(version_ - 1 - context.version_) < MAX_RECOVERY_VERSION_RANGE) {
                    auto& recovery_map = rt_cache_.current_reading_.recovery_records_[static_cast<uint16_t>(version_ - 1 - context.version_)];
                    ++rt_cache_.current_reading_.recovery_found_counts_[static_cast<uint16_t>(version_ - 1 - context.version_)];
                    auto iter = recovery_map.find(context.get_tls_info());
                    if (iter == recovery_map.end()) {
                        recovery_map[context.get_tls_info()] = context.seq_;
                    } else {
                        iter->value() = bq::min_value(iter->value(), context.seq_);
                    }
#ifdef BQ_UNIT_TEST
                    auto& seq_map = rt_cache_.current_reading_.recovery_seq_records_[static_cast<uint16_t>(version_ - 1 - context.version_)];
                    auto seq_iter = seq_map.find(context.get_tls_info());
                    if (seq_iter == seq_map.end()) {
                        seq_map[context.get_tls_info()] = bq::hash_map<uint32_t, uint16_t>();
                    }
                    seq_map[context.get_tls_info()][context.seq_]++;
#endif
                }
                block = group.value().get_data_head().stage_.next(block);
            }
            group = hp_buffer_.next(group, group_list::lock_type::no_lock);
        }

        // Recover oversize buffers
        if (!config_.storage) {
            return;
        }
        bq::string over_size_memory_map_folder = config_.storage->os_dir();
        if (bq::file_manager::is_dir(over_size_memory_map_folder)) {
            bq::array<bq::string> sub_names = bq::file_manager::get_sub_dirs_and_files_name(over_size_memory_map_folder);
            for (const bq::string& file_name : sub_names) {
                bq::string full_path = bq::file_manager::combine_path(over_size_memory_map_folder, file_name);
                if (!file_name.end_with(".mmap")) {
                    bq::util::log_device_console(bq::log_level::warning, "remove invalid mmap file:%s", full_path.c_str());
                    config_.storage->remove(full_path);
                    continue;
                }
                char* end_ptr = nullptr;
                errno = 0;
                bq::string file_name_cpy = file_name.substr(0, file_name.size() - strlen(".mmap"));
                uint64_t u64_value = strtoull(file_name_cpy.c_str(), &end_ptr, 10);
                if (errno == ERANGE
                    || file_name_cpy.is_empty()
                    || end_ptr != file_name_cpy.c_str() + file_name_cpy.size()) {
                    bq::util::log_device_console(bq::log_level::warning, "remove invalid mmap file:%s", full_path.c_str());
                    config_.storage->remove(full_path);
                    continue;
                }
                uint64_t file_size = bq::file_manager::get_file_size(full_path);
                uint32_t default_buffer_size = static_cast<uint32_t>(BQ_CACHE_LINE_SIZE);
                while (default_buffer_size < UINT32_MAX) {
                    uint32_t map_size = oversize_buffer::calculate_size_of_memory(default_buffer_size);
                    size_t desired_file_size = bq::memory_map::get_min_size_of_memory_map_file(0, map_size);
                    if (desired_file_size == file_size) {
                        break;
                    }
                    default_buffer_size <<= 1;
                }
                if (default_buffer_size == UINT32_MAX) {
                    bq::util::log_device_console(bq::log_level::warning, "remove invalid mmap file:%s, invalid size:%" PRIu64, full_path.c_str(), static_cast<uint64_t>(file_size));
                    config_.storage->remove(full_path);
                    continue;
                }
                if (u64_value > current_oversize_buffer_index_.load(bq::platform::memory_order::relaxed)) {
                    current_oversize_buffer_index_.store(u64_value, bq::platform::memory_order::seq_cst);
                }
                auto recovery_buffer = bq::make_unique<oversize_buffer_obj_def>(default_buffer_size, full_path, false);
                if (!recovery_buffer->buffer_.is_valid()) {
                    bq::util::log_device_console(bq::log_level::warning, "remove invalid mmap file when recovery:%s, invalid buffer", full_path.c_str());
                    recovery_buffer.reset();
                    config_.storage->remove(full_path);
                    continue;
                }
                const auto& oversize_buffer_context = recovery_buffer->buffer_.get_misc_data<context_head>();
                const uint16_t version_idx = static_cast<uint16_t>(version_ - 1 - oversize_buffer_context.version_);
                const bool is_valid_recovery_version = version_idx < MAX_RECOVERY_VERSION_RANGE;
                const bool has_parent_record = is_valid_recovery_version
                    && (rt_cache_.current_reading_.recovery_records_[version_idx].find(oversize_buffer_context.get_tls_info())
                        != rt_cache_.current_reading_.recovery_records_[version_idx].end());
                if (oversize_buffer_context.seq_ != UINT32_MAX
                    || oversize_buffer_context.is_external_ref_ != true
                    || !is_valid_recovery_version) {
                    bq::util::log_device_console(bq::log_level::warning, "remove invalid mmap file when recovery:%s, invalid context", full_path.c_str());
                    recovery_buffer.reset();
                    config_.storage->remove(full_path);
                } else if (!has_parent_record) {
                    // Already consumed before exit or orphaned without an LP parent; cannot be referenced.
                    recovery_buffer.reset();
                    config_.storage->remove(full_path);
                } else {
                    temprorary_oversize_buffer_.buffers_array_.emplace_back(bq::move(recovery_buffer));
                }
            }
        }
#ifdef BQ_UNIT_TEST
        // Debug output
        // bq::util::set_log_device_console_min_level(bq::log_level::info);
        // bq::util::log_device_console(bq::log_level::info, "log_buffer recovery records:");
        for (size_t i = 0; i < rt_cache_.current_reading_.recovery_records_.size(); ++i) {
            // bq::util::log_device_console(bq::log_level::info, " version :%" PRIu64, static_cast<uint64_t>(version_ - 1U - i));
            for (const auto& record : rt_cache_.current_reading_.recovery_records_[i]) {
                const auto& seq_map = rt_cache_.current_reading_.recovery_seq_records_[i][record.key()];
                bq::util::log_device_console(bq::log_level::info, "\t\t tls_info addr: %p, min valid seq: %" PRIu32 ", max valid seq:%" PRIu64, record.key(), record.value(), static_cast<uint64_t>(record.value() + seq_map.size() - 1));
                auto cur_min_seq = record.value();
                auto left_count = static_cast<uint32_t>(seq_map.size());
                while (left_count > 0) {
                    auto seq_iter = seq_map.find(cur_min_seq);
                    if (seq_iter == seq_map.end()) {
                        bq::util::log_device_console(bq::log_level::error, "miss seq:%" PRIu32, cur_min_seq);
                    } else if (seq_iter->value() != 1) {
                        bq::util::log_device_console(bq::log_level::error, "duplicate seq:%" PRIu32 ", count:%" PRIu16, cur_min_seq, seq_iter->value());
                    }
                    --left_count;
                    ++cur_min_seq;
                }
            }
        }
        // bq::util::set_log_device_console_min_level(bq::log_level::warning);
#endif
    }

}