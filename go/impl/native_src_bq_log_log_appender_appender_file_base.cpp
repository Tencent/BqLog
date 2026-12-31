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
#include "native_src_bq_log_log_appender_appender_file_base.h"
#if defined(BQ_WIN)
#include "native_src_bq_common_platform_win64_includes_begin.h"
#endif
#include "native_src_bq_common_bq_common.h"
#include "native_src_bq_log_log_log_imp.h"
#include "native_src_bq_log_types_storage_log_storage.h"
#include "native_src_bq_log_utils_log_utils.h"

namespace bq {
    static constexpr size_t CACHE_READ_DEFAULT_SIZE = 32 * 1024;
    static constexpr size_t CACHE_WRITE_MIN_SIZE = 64 * 1024;
    static constexpr size_t CACHE_WRITE_MAX_SIZE = 4 * 1024 * 1024;

    // An indexed file is "<file_name><date_part><index><ext>", date_part being "_" or "_<YYYYMMDD>_".
    // The index scan and both cleanups read a name through parse_indexed_file_name(), so the rule lives in one place.
    static constexpr char INDEXED_FILE_DATE_PART_FORMAT[] = "_%Y%m%d_";
    static constexpr size_t INDEXED_FILE_DATE_PART_DIGITS = 8; // the date the format above renders; change the two together

    // Rejects the files of another appender whose name starts with this one ("logs/app" against "logs/app_error_1.log").
    static bool parse_indexed_file_name(const bq::string& name, const bq::string& file_name, const bq::string& ext_name, bq::string* date_part = nullptr, int32_t* index = nullptr)
    {
        if (name.size() <= file_name.size() + 1 + ext_name.size() || !name.begin_with(file_name) || name[file_name.size()] != '_' || !name.end_with(ext_name)) {
            return false;
        }
        const size_t end = name.size() - ext_name.size();
        size_t index_begin = file_name.size() + 1;
        size_t index_end = index_begin;
        bq::string parsed_date_part = "_";
        while (index_end < end && name[index_end] >= '0' && name[index_end] <= '9') {
            ++index_end;
        }
        if (index_end < end && name[index_end] == '_') {
            if (index_end - index_begin != INDEXED_FILE_DATE_PART_DIGITS) {
                return false;
            }
            parsed_date_part = name.substr(file_name.size(), index_end + 1 - file_name.size());
            index_begin = index_end + 1;
            index_end = index_begin;
            while (index_end < end && name[index_end] >= '0' && name[index_end] <= '9') {
                ++index_end;
            }
        }
        if (index_end != end || index_end == index_begin) {
            return false;
        }
        int64_t parsed_index = 0;
        for (size_t pos = index_begin; pos < index_end; ++pos) {
            parsed_index = parsed_index * 10 + (name[pos] - '0');
            if (parsed_index > INT32_MAX) {
                return false;
            }
        }
        if (date_part) {
            *date_part = parsed_date_part;
        }
        if (index) {
            *index = static_cast<int32_t>(parsed_index);
        }
        return true;
    }

#if defined(BQ_UNIT_TEST)
    static appender_file_base::flush_hook_fn s_flush_hook_fn = nullptr;
    static void* s_flush_hook_user = nullptr;

    void appender_file_base::set_flush_hook(flush_hook_fn fn, void* user)
    {
        s_flush_hook_fn = fn;
        s_flush_hook_user = user;
    }

    void appender_file_base::invoke_flush_hook(flush_hook_point point) const
    {
        if (s_flush_hook_fn) {
            s_flush_hook_fn(this, point, s_flush_hook_user);
        }
    }

    size_t appender_file_base::test_flush_state_offset()
    {
        return offsetof(mmap_head, flush_state_);
    }

    void appender_file_base::test_append_write_cache_tail(const void* data, size_t size)
    {
        // No mark_write_finished: these bytes arrive after the flush took its snapshot.
        const write_with_cache_handle handle = alloc_write_cache(size);
        memcpy(handle.data_, data, size);
        return_write_cache(handle);
    }
#endif

    appender_file_base::~appender_file_base()
    {
        if (get_pendding_flush_written_size() == 0) {
            if (cache_write_entity_) {
                cache_write_entity_->set_delete_mmap_when_destruct(true);
            }
        }
        if (flush_when_destruct_) {
            flush_write_cache();
        }
    }

    void appender_file_base::set_flush_state_transforming()
    {
        auto& state = BQ_PACK_ACCESS_BY_TYPE(cache_write_head_->flush_state_, bq::platform::atomic<uint32_t>);
        // seq_cst so the compiler cannot move the in-place transform ahead of this store; a
        // process crash leaves the mapped pages in program order, so no hardware barrier is needed.
        state.store(static_cast<uint32_t>(flush_transforming), bq::platform::memory_order::seq_cst);
    }

    void appender_file_base::set_flush_state_idle()
    {
        auto& state = BQ_PACK_ACCESS_BY_TYPE(cache_write_head_->flush_state_, bq::platform::atomic<uint32_t>);
        // Must follow the cursor and file size updates.
        state.store_release(static_cast<uint32_t>(flush_idle));
    }

#if defined(BQ_UNIT_TEST)
    uint32_t appender_file_base::test_read_flush_state() const
    {
        return read_flush_state_is_transforming() ? static_cast<uint32_t>(flush_transforming) : static_cast<uint32_t>(flush_idle);
    }
#endif

    bool appender_file_base::read_flush_state_is_transforming() const
    {
        if (!cache_write_head_) {
            return false;
        }
        const auto& state = BQ_PACK_ACCESS_BY_TYPE(cache_write_head_->flush_state_, bq::platform::atomic<uint32_t>);
        const uint32_t value = state.load_acquire();
        return value != flush_idle;
    }

    void appender_file_base::clear_flush_state()
    {
        if (!cache_write_head_) {
            return;
        }
        auto& state = BQ_PACK_ACCESS_BY_TYPE(cache_write_head_->flush_state_, bq::platform::atomic<uint32_t>);
        state.store_release(static_cast<uint32_t>(flush_idle));
    }

    void appender_file_base::on_flush_transform(uint8_t* data, size_t size, uint64_t file_pos)
    {
        (void)data;
        (void)size;
        (void)file_pos;
    }

    bool appender_file_base::on_flush_before_transform(size_t pending_size, uint64_t file_pos)
    {
        (void)pending_size;
        (void)file_pos;
        return true;
    }

    void appender_file_base::flush_write_cache()
    {
        if (!file_) {
            return;
        }
        size_t real_write_size = 0;
        size_t need_write_size = static_cast<size_t>(cache_write_head_->cache_write_finished_cursor_);
        const uint64_t flush_file_pos = current_file_size_;
        if (transform_enabled_) {
            if (!on_flush_before_transform(need_write_size, flush_file_pos)) {
                return;
            }
            set_flush_state_transforming();
            on_flush_transform(cache_write_, need_write_size, flush_file_pos);
#if defined(BQ_UNIT_TEST)
            invoke_flush_hook(flush_hook_point::after_transform);
#endif
        }
        int32_t error_code = bq::platform::write_file(file_.platform_handle(), (const void*)cache_write_, need_write_size, real_write_size);
        // Turn what the write did not take back into plaintext.
        if (transform_enabled_ && real_write_size < need_write_size) {
            on_flush_transform(cache_write_ + real_write_size, need_write_size - real_write_size, flush_file_pos + real_write_size);
        }
#if defined(BQ_UNIT_TEST)
        invoke_flush_hook(flush_hook_point::after_write);
#endif
        // One move for both the unwritten bytes and whatever was appended behind them.
        if (cache_write_cursor_ > real_write_size) {
            memmove(cache_write_, cache_write_ + static_cast<ptrdiff_t>(real_write_size), static_cast<size_t>(cache_write_cursor_ - real_write_size));
        }
        cache_write_head_->cache_write_finished_cursor_ -= real_write_size;
        cache_write_cursor_ -= real_write_size;
        set_current_file_size(current_file_size_ + real_write_size);
        if (transform_enabled_) {
            set_flush_state_idle();
        }
        if (cache_write_entity_->size() > write_cache_target_size_
            && get_total_used_write_cache_size() <= (CACHE_READ_DEFAULT_SIZE >> 1)) {
            resize_cache_write_entity(write_cache_target_size_);
        }
        const bool is_disk_full_error = (error_code ==
#if defined(BQ_WIN)
                ERROR_DISK_FULL
            || error_code == ERROR_HANDLE_DISK_FULL
#else
            ENOSPC
#endif
        );
        // disk_full_drop_ state machine.
        //   set: disk is full right now. New entries arriving at log_impl
        //        are dropped at the door so the cache cannot grow without
        //        bound while we wait for the disk to free up. Whatever is
        //        ALREADY in cache stays there - we will keep retrying it
        //        on every subsequent flush so it eventually lands on disk
        //        once space is back.
        //   clear: a flush completed cleanly AND drained the entire pending
        //        payload. log_impl resumes accepting new entries.
        if (is_disk_full_error) {
            disk_full_drop_ = true;
        } else if (error_code == 0 && real_write_size == need_write_size) {
            disk_full_drop_ = false;
        }
        if (error_code != 0 && !is_disk_full_error) {
            char error_text[256] = { 0 };
            auto epoch = bq::platform::high_performance_epoch_ms();
            struct tm time_st;
            time_zone_.get_tm_by_epoch(epoch, time_st);
            snprintf(error_text, sizeof(error_text), "%s %" PRId32 "-%02" PRId32 "-%02" PRId32 " %02" PRId32 ":%02" PRId32 ":%02" PRId32 " appender_file_base write_file error code:%" PRId32 ", trying open new file real_write_size : %" PRIu64 ", need_write_size : %" PRIu64 "\n",
                time_zone_.get_time_zone_str().c_str(),
                time_st.tm_year + 1900, time_st.tm_mon + 1, time_st.tm_mday, time_st.tm_hour, time_st.tm_min, time_st.tm_sec,
                error_code, static_cast<uint64_t>(real_write_size), static_cast<uint64_t>(need_write_size));
            string path = TO_ABSOLUTE_PATH("bqLog/write_file_error.log", 0);
            bq::file_manager::append_all_text(path, error_text);
            bq::util::log_device_console_plain_text(log_level::warning, error_text);
            open_new_indexed_file_by_name();
        }
    }

    void appender_file_base::flush_write_io()
    {
        if (file_) {
            if (!file_manager::instance().flush_file(file_)) {
                int32_t err_code = file_manager::instance().get_and_clear_last_file_error();
                if (err_code != 0) {
                    char ids[32] = { 0 };
                    snprintf(ids, 32, "%" PRId32, err_code);
                    string path = TO_ABSOLUTE_PATH("bqLog/flush_file_error.log", 0);
                    bq::file_manager::write_all_text(path, ids);
                    bq::util::log_device_console(log_level::warning, "appender_file_base::flush_write_io error, file_path:%s, error code:%" PRId32, file_.abs_file_path().c_str(), err_code);
                }
            }
        }
    }

    bool appender_file_base::init_impl(const bq::property_value& config_obj)
    {
        if (!set_basic_configs(config_obj)) {
            // nothing to open, and the sizes below are only assigned by a successful parse
            return false;
        }
        if (is_recovery_enabled()) {
            try_recover();
            clean_cache_write();
        }
        assert(get_total_used_write_cache_size() <= write_cache_target_size_);
        resize_cache_write_entity(write_cache_target_size_);
        return true;
    }

    bool appender_file_base::reset_impl(const bq::property_value& config_obj)
    {
        bq::string prev_config_file_name = config_file_name_;
        auto prev_base_dir_type = base_dir_type_;
        if (!set_basic_configs(config_obj)) {
            return false;
        }
        return (prev_config_file_name == config_file_name_) && (prev_base_dir_type == base_dir_type_);
    }

    void appender_file_base::on_file_open(bool is_new_created)
    {
        (void)is_new_created;
    }

    bool appender_file_base::seek_read_file_absolute(uint64_t pos)
    {
        bool result = file_manager::instance().seek(file_, file_manager::seek_option::begin, static_cast<int64_t>(pos));
        if (result) {
            read_file_pos_ = pos;
            clear_read_cache();
            cache_read_eof_ = false;
        }
        return result;
    }

    void appender_file_base::seek_read_file_offset(int32_t offset)
    {
        int64_t final_cursor = (int64_t)cache_read_cursor_ + offset;
        if (final_cursor >= 0 && final_cursor <= (int64_t)cache_read_.size()) {
            cache_read_cursor_ = static_cast<size_t>(static_cast<size_t_to_int_t>(cache_read_cursor_) + offset);
            read_file_pos_ = static_cast<uint64_t>(static_cast<int64_t>(read_file_pos_) + offset);
        } else {
            assert(false && "not implemented");
        }
    }

    bool appender_file_base::on_log_item_recovery_begin(bq::log_entry_handle& read_handle)
    {
        flush_write_cache();
        return refresh_file_handle(read_handle);
    }

    void appender_file_base::on_log_item_recovery_end()
    {
    }

    bool appender_file_base::on_log_item_new_begin(bq::log_entry_handle& read_handle)
    {
        flush_write_cache();
        return refresh_file_handle(read_handle);
    }

    appender_file_base::read_with_cache_handle appender_file_base::read_with_cache(size_t size)
    {
        auto left_size = cache_read_.size() - cache_read_cursor_;
        if (left_size < size) {
            cache_read_.erase(cache_read_.begin(), cache_read_cursor_);
            auto total_size = bq::max_value(size, CACHE_READ_DEFAULT_SIZE);
            auto fill_size = total_size - left_size;
            uint64_t physical_read_pos = read_file_pos_ + left_size;
            uint64_t file_readable_left = (current_file_size_ > physical_read_pos)
                ? (current_file_size_ - physical_read_pos)
                : static_cast<uint64_t>(0);
            if (static_cast<uint64_t>(fill_size) > file_readable_left) {
                // `fill_size` may be a corrupt / grossly oversized value (e.g. a bogus item
                // length decoded from a damaged binary log file, up to ~4GB). Without
                // this clamp, fill_uninitialized() below would try to allocate gigabytes
                // up front and abort on low-memory devices.
                fill_size = static_cast<size_t>(file_readable_left);
            }
            cache_read_.fill_uninitialized(fill_size);
            auto read_size = file_manager::instance().read_file(file_, cache_read_.begin() + static_cast<ptrdiff_t>(left_size), fill_size);
            cache_read_cursor_ = 0;
            if (read_size < fill_size) {
                cache_read_.erase(cache_read_.begin() + static_cast<ptrdiff_t>(left_size + read_size), fill_size - read_size);
            }
        }
        bq::appender_file_base::read_with_cache_handle result;
        result.data_ = cache_read_.begin() + static_cast<ptrdiff_t>(cache_read_cursor_);
        result.len_ = bq::min_value(size, cache_read_.size() - cache_read_cursor_);
        if (result.len_ < size) {
            cache_read_eof_ = true;
        }
        cache_read_cursor_ += result.len_;
        read_file_pos_ += result.len_;
        return result;
    }

    void appender_file_base::clear_read_cache()
    {
        cache_read_cursor_ = 0;
        cache_read_.clear();
        if (cache_read_.capacity() > CACHE_READ_DEFAULT_SIZE) {
            cache_read_.shrink();
        }
    }

    void appender_file_base::make_room_in_write_cache(size_t size)
    {
        flush_write_cache();
        const uint64_t need_cache_write_size = cache_write_cursor_ + static_cast<uint64_t>(size);
        if (need_cache_write_size > get_cache_write_size()) {
            uint64_t new_cache_size = bq::roundup_pow_of_two(need_cache_write_size + cache_write_head_size_ + cache_write_padding_);
            resize_cache_write_entity(static_cast<size_t>(new_cache_size));
        }
    }

    size_t appender_file_base::direct_write(const void* data, size_t size, bq::file_manager::seek_option seek_opt, int64_t seek_offset)
    {
        size_t real_write_size = bq::file_manager::instance().write_file(file_, data, size, seek_opt, seek_offset);
        bq::file_manager::instance().seek(file_, bq::file_manager::seek_option::end, static_cast<int64_t>(0));
        set_current_file_size(bq::file_manager::instance().get_file_size(file_));
        return real_write_size;
    }
    bool appender_file_base::on_appender_file_recovery_begin()
    {
        if (cache_write_entity_->size() < static_cast<size_t>(cache_write_ - static_cast<uint8_t*>(cache_write_entity_->data()))) {
            bq::util::log_device_console(bq::log_level::warning, "%s too small, give up recovery!", file_.abs_file_path().c_str());
            return false;
        }
        if (cache_write_cursor_ > cache_write_head_->write_cache_size_) {
            bq::util::log_device_console(bq::log_level::warning, "%s cache_write_cursor_, give up recovery!", file_.abs_file_path().c_str());
            return false;
        }
        if (cache_write_ + cache_write_head_->write_cache_size_ > static_cast<uint8_t*>(cache_write_entity_->data()) + cache_write_entity_->size()) {
            bq::util::log_device_console(bq::log_level::warning, "%s cache_write_ invalid, give up recovery!", file_.abs_file_path().c_str());
            return false;
        }
        return true;
    }

    void appender_file_base::on_appender_file_recovery_end()
    {
    }

    void appender_file_base::set_flush_when_destruct(bool flush)
    {
        flush_when_destruct_ = flush;
    }

    bool appender_file_base::get_flush_when_destruct() const
    {
        return flush_when_destruct_;
    }

    bool appender_file_base::open_file_for_entry(const log_entry_handle& handle)
    {
        bool need_create_new_file = (!file_) || file_size_limit_reached_;
        if ((!need_create_new_file) && enable_rolling_log_file_) {
            auto current_time_epoch = (handle.get_log_head()).timestamp_epoch;
            if (current_time_epoch > current_file_expire_time_epoch_ms_) {
                need_create_new_file = true;
                bq::util::log_device_console(bq::log_level::info, "need_create_new_file");
            }
        }
        if (need_create_new_file) {
            auto current_time_epoch = (handle.get_log_head()).timestamp_epoch;
            uint64_t ms_per_day = 60 * 60 * 24 * 1000;
            current_file_expire_time_epoch_ms_ = static_cast<uint64_t>(static_cast<int64_t>(current_time_epoch) + time_zone_.get_time_zone_diff_to_gmt_ms());
            // get next day ms
            uint64_t check_ms_ = (current_file_expire_time_epoch_ms_ / ms_per_day + 1) * ms_per_day;
            current_file_expire_time_epoch_ms_ = current_file_expire_time_epoch_ms_ - (current_file_expire_time_epoch_ms_ % ms_per_day) + ms_per_day;
            if (check_ms_ != current_file_expire_time_epoch_ms_) {
                bq::util::log_device_console(bq::log_level::error, "exception: set expire_time in refresh_file_handle!!!");
            }
            current_file_expire_time_epoch_ms_ = static_cast<uint64_t>(static_cast<int64_t>(current_file_expire_time_epoch_ms_) - time_zone_.get_time_zone_diff_to_gmt_ms());
            if (file_) {
                flush_write_cache();
                flush_write_io();
            }
            clear_read_cache();
            open_new_indexed_file_by_name();
        }
        return static_cast<bool>(file_);
    }

    bool appender_file_base::open_file_with_write_exclusive(const bq::string& file_path)
    {
        string path = TO_ABSOLUTE_PATH(file_path, base_dir_type_);
        file_ = file_manager::instance().open_file(path, file_open_mode_enum::auto_create | file_open_mode_enum::read_write | file_open_mode_enum::exclusive);
        if (!file_) {
            return false;
        }
        set_current_file_size(file_manager::instance().get_file_size(file_));
        return true;
    }

    void appender_file_base::resize_cache_write_entity(size_t new_size)
    {
        assert(get_total_used_write_cache_size() <= new_size);
        bool new_created = !cache_write_entity_;
        if (new_created) {
            cache_write_entity_ = bq::make_unique<bq::normal_buffer>(new_size, is_recovery_enabled() ? get_mmap_file_path() : "", true);
        } else {
            cache_write_entity_->resize(new_size);
        }
        cache_write_head_ = static_cast<mmap_head*>(cache_write_entity_->data());
        if (new_created) {
            cache_write_head_->cache_write_finished_cursor_ = 0;
            cache_write_head_->flush_state_ = flush_idle;
        }
        refresh_cache_write_ptr();
    }

    void appender_file_base::refresh_cache_write_ptr()
    {
        if (cache_write_head_) {
            cache_write_ = reinterpret_cast<uint8_t*>(cache_write_head_) + static_cast<ptrdiff_t>(cache_write_head_size_) + static_cast<ptrdiff_t>(cache_write_padding_);
            cache_write_head_->write_cache_size_ = static_cast<uint64_t>((static_cast<uint8_t*>(cache_write_entity_->data()) + cache_write_entity_->size()) - cache_write_);
        } else {
            cache_write_ = nullptr;
        }
    }

    bq::string appender_file_base::get_mmap_file_path() const
    {
        assert(is_recovery_enabled() && "appender mmap path is only requested when recovery is enabled");
        return parent_log_->get_storage()->appender_path(get_name());
    }

    void appender_file_base::clean_cache_write()
    {
        if (cache_write_head_) {
            cache_write_head_->cache_write_finished_cursor_ = 0;
            cache_write_head_->flush_state_ = flush_idle;
        }
        cache_write_cursor_ = 0;
        cache_write_padding_ = 0;
        refresh_cache_write_ptr();
    }

    bool appender_file_base::is_recovery_enabled() const
    {
        return parent_log_->get_buffer().get_config().need_recovery;
    }

    bool appender_file_base::set_basic_configs(const bq::property_value& config_obj)
    {
        config_file_name_.clear();
        if (!is_valid_file_name(config_obj)) {
            util::log_device_console(bq::log_level::error,
                "appender \"%s\" init failed, a file appender needs a non-empty \"file_name\" config",
                get_name().c_str());
            return false;
        }
        config_file_name_ = ((string)config_obj["file_name"]).trim();

        if (config_obj["base_dir_type"].is_integral()) {
            base_dir_type_ = static_cast<int32_t>((bq::property_value::integral_type)config_obj["base_dir_type"]);
        } else {
            base_dir_type_ = 0;
        }

        if (config_obj["always_create_new_file"].is_bool()) {
            always_create_new_file_ = (bool)config_obj["always_create_new_file"];
        } else {
            always_create_new_file_ = false;
        }

        int64_t configured_max_file_size = 0;
        if (config_obj["max_file_size"].is_integral()) {
            configured_max_file_size = static_cast<int64_t>(config_obj["max_file_size"]);
        }
        const int64_t platform_max_file_size = bq::platform::get_max_supported_file_size();
        max_file_size_ = static_cast<uint64_t>(bq::platform::cap_max_file_size(configured_max_file_size, platform_max_file_size));
        refresh_file_size_limit();
        if (max_file_size_ != static_cast<uint64_t>(configured_max_file_size)) {
            bq::util::log_device_console(bq::log_level::warning,
                "this build addresses at most %" PRId64 " bytes of one file, so \"%s\" starts a new file at that size instead of %" PRId64,
                platform_max_file_size, config_file_name_.c_str(), configured_max_file_size);
        }

        if (config_obj["expire_time_seconds"].is_integral()) {
            expire_time_ms_ = (uint64_t)config_obj["expire_time_seconds"] * 1000;
        } else if (config_obj["expire_time_days"].is_integral()) {
            expire_time_ms_ = (uint64_t)config_obj["expire_time_days"] * 3600 * 24 * 1000;
        } else {
            expire_time_ms_ = 0;
        }

        if (config_obj["capacity_limit"].is_integral()) {
            capacity_limit_ = (uint64_t)config_obj["capacity_limit"];
        } else {
            capacity_limit_ = 0;
        }

        write_cache_target_size_ = DEFAULT_WRITE_CACHE_SIZE;
        if (config_obj["write_cache_size"].is_integral()) {
            int64_t configured_size = static_cast<int64_t>(config_obj["write_cache_size"]);
            if (configured_size > 0) {
                size_t clamped_size = static_cast<size_t>(configured_size);
                clamped_size = bq::max_value(CACHE_WRITE_MIN_SIZE, clamped_size);
                clamped_size = bq::min_value(CACHE_WRITE_MAX_SIZE, clamped_size);
                write_cache_target_size_ = static_cast<size_t>(bq::roundup_pow_of_two(clamped_size));
            }
        }

        if (config_obj["enable_rolling_log_file"].is_bool()) {
            enable_rolling_log_file_ = (bool)config_obj["enable_rolling_log_file"];
        } else {
            enable_rolling_log_file_ = true;
        }
        return true;
    }

    void appender_file_base::refresh_cache_write_head_size(bool need_recovery, const bq::string& mmap_file_abs_path)
    {
        size_t new_head_size = 0;
        if (need_recovery) {
            new_head_size = static_cast<size_t>(BQ_POD_RUNTIME_OFFSET_OF(mmap_head, file_path_))
                + bq::align_8(mmap_file_abs_path.size());
        } else {
            new_head_size = sizeof(mmap_head);
        }
        assert(cache_write_cursor_ == 0 && "calling to appender_file_base::refresh_cache_write_head_size is not allowed when cache write is not empty!");
        auto current_total_size = cache_write_entity_->size();
        auto current_using_size = get_total_used_write_cache_size();

        auto new_total_size = current_total_size;
        if (new_head_size > cache_write_head_size_) {
            if (current_using_size + new_head_size - cache_write_head_size_ > current_total_size) {
                assert(false && "impossible used cache size when calling refresh_cache_write_head_size");
                new_total_size = current_using_size + new_head_size - cache_write_head_size_;
            }
        }
        cache_write_head_size_ = new_head_size;
        resize_cache_write_entity(new_total_size);
    }

    bool appender_file_base::discard_recovery_cache()
    {
        // A head left pointing into a failed mapping would be dereferenced by clean_cache_write().
        cache_write_head_ = nullptr;
        cache_write_ = nullptr;
        cache_write_entity_.reset();
        cache_write_head_size_ = sizeof(mmap_head);
        cache_write_cursor_ = 0;
        cache_write_padding_ = 0;
        return false;
    }

    bool appender_file_base::try_recover()
    {
        bq::string mmap_file_path = get_mmap_file_path();
        const uint64_t file_size = bq::file_manager::get_file_size(mmap_file_path);
        cache_write_entity_ = bq::make_unique<bq::normal_buffer>(static_cast<size_t>(file_size), mmap_file_path, false);
        if (!cache_write_entity_->is_memory_mapped()) {
            return discard_recovery_cache();
        }

        cache_write_head_ = static_cast<mmap_head*>(cache_write_entity_->data());
        if (cache_write_entity_->size() <= BQ_POD_RUNTIME_OFFSET_OF(mmap_head, file_path_)) {
            bq::util::log_device_console(bq::log_level::warning, "%s too small, give up recovery!", mmap_file_path.c_str());
            return discard_recovery_cache();
        }
        const size_t file_path_offset = BQ_POD_RUNTIME_OFFSET_OF(mmap_head, file_path_);
        const size_t file_path_capacity = cache_write_entity_->size() - file_path_offset;
        if (cache_write_head_->file_path_size_ == 0
            || static_cast<size_t>(cache_write_head_->file_path_size_) > file_path_capacity) {
            bq::util::log_device_console(bq::log_level::warning, "%s has no valid recovery file path, give up recovery!", mmap_file_path.c_str());
            return discard_recovery_cache();
        }
        bq::string current_file_path;
        current_file_path.insert_batch(current_file_path.end(), cache_write_head_->file_path_, static_cast<size_t>(cache_write_head_->file_path_size_));
        cache_write_head_size_ = file_path_offset
            + bq::align_8(current_file_path.size());

        if (file_manager::is_file(current_file_path)) {
            file_ = file_manager::instance().open_file(current_file_path, file_open_mode_enum::read_write | file_open_mode_enum::exclusive);
        }
        if (!file_) {
            bq::util::log_device_console(bq::log_level::warning, "%s failed to open log file %s, give up recovery!", mmap_file_path.c_str(), current_file_path.c_str());
            return discard_recovery_cache();
        }
        set_current_file_size(file_manager::instance().get_file_size(file_));
        cache_write_cursor_ = static_cast<size_t>(cache_write_head_->cache_write_finished_cursor_);
        int64_t caculated_padding = static_cast<int64_t>(cache_write_entity_->size()) - static_cast<int64_t>(cache_write_head_size_) - static_cast<int64_t>(cache_write_head_->write_cache_size_);
        if (caculated_padding < static_cast<int64_t>(0) || caculated_padding >= static_cast<int64_t>(UINT8_MAX)) {
            bq::util::log_device_console(bq::log_level::warning, "%s invalid mmap head data, give up recovery! calculated padding:%" PRId64, mmap_file_path.c_str(), caculated_padding);
            file_manager::instance().close_file(file_);
            return discard_recovery_cache();
        }
        cache_write_padding_ = static_cast<uint8_t>(caculated_padding);
        refresh_cache_write_ptr();
        const bool was_transforming = read_flush_state_is_transforming();
        if (was_transforming) {
            const size_t discarded = static_cast<size_t>(cache_write_head_->cache_write_finished_cursor_);
            if (discarded > 0) {
                // Part of it may be ciphertext and part may already be in the file, so it cannot be replayed.
                bq::util::log_device_console(bq::log_level::warning,
                    "%s was interrupted during a flush window, discarding %" PRIu64 " bytes of pending data; the log file itself is left as it is",
                    mmap_file_path.c_str(), static_cast<uint64_t>(discarded));
                cache_write_head_->cache_write_finished_cursor_ = 0;
                cache_write_cursor_ = 0;
            }
            clear_flush_state();
        } else if (cache_write_head_->cache_write_finished_cursor_ > 0) {
            if (!on_appender_file_recovery_begin()) {
                file_manager::instance().close_file(file_);
                return discard_recovery_cache();
            }
            flush_write_cache();
            if (get_pendding_flush_written_size() != 0) {
                bq::util::log_device_console(bq::log_level::warning, "%s recovery data was not fully flushed, give up recovery!", mmap_file_path.c_str());
                file_manager::instance().close_file(file_);
                return discard_recovery_cache();
            }
            on_appender_file_recovery_end();
        }
        file_manager::instance().close_file(file_);
        return true;
    }

    void appender_file_base::open_new_indexed_file_by_name()
    {
        bool is_prev_file_exist = file_;
        file_manager::instance().close_file(file_);
        clean_cache_write();
        clear_all_expired_files();
        clear_all_limit_files();

        auto dir_name = bq::file_manager::get_directory_from_path(config_file_name_);
        auto file_name = bq::file_manager::get_file_name_from_path(config_file_name_);

        char time_str_buf[128];
        auto epoch = bq::platform::high_performance_epoch_ms();
        struct tm time_st;
        time_zone_.get_tm_by_epoch(epoch, time_st);
        strftime(time_str_buf, sizeof(time_str_buf), INDEXED_FILE_DATE_PART_FORMAT, &time_st);

        const bq::string today_date_part = enable_rolling_log_file_ ? static_cast<const char*>(time_str_buf) : "_";
        const bq::string ext_name_with_dot = get_file_ext_name();

        int32_t max_index = 0;
        string path = TO_ABSOLUTE_PATH(dir_name, base_dir_type_);
        bq::array<bq::string> exist_files = bq::file_manager::get_sub_dirs_and_files_name(path);
        for (const bq::string& name : exist_files) {
            bq::string full_name_in_absolute_path = bq::file_manager::combine_path(path, name);
            if (!bq::file_manager::is_file(full_name_in_absolute_path)) {
                continue;
            }
            bq::string date_part;
            int32_t index = 0;
            if (parse_indexed_file_name(name, file_name, ext_name_with_dot, &date_part, &index) && date_part == today_date_part && index > max_index) {
                max_index = index;
            }
        }
        if (is_prev_file_exist || max_index == 0 || always_create_new_file_) {
            // open a new file
            max_index++;
        } else {
            // can we reuse prev file
        }

        string full_path = TO_ABSOLUTE_PATH(dir_name, base_dir_type_);
        bq::file_manager::create_directory(full_path);
        bool need_open_new_file = true;
        bool disk_full_detected = false;
        while (need_open_new_file) {
            char idx_buff[32];
            snprintf(idx_buff, sizeof(idx_buff), "%" PRId32, max_index++);
            bq::string file_relative_path = config_file_name_ + today_date_part + idx_buff + ext_name_with_dot;
            bq::string absolute_file_path = TO_ABSOLUTE_PATH(file_relative_path, base_dir_type_);
            parse_file_context parse_context(absolute_file_path);

            bool open_ok = open_file_with_write_exclusive(absolute_file_path);
            if (!open_ok) {
                int32_t err = bq::file_manager::get_and_clear_last_file_error();
                bool is_disk_full = false;
#if defined(BQ_WIN)
                is_disk_full = (err == static_cast<int32_t>(ERROR_DISK_FULL)
                    || err == static_cast<int32_t>(ERROR_HANDLE_DISK_FULL));
#else
                is_disk_full = (err == ENOSPC);
#endif
                if (is_disk_full) {
                    --max_index;
                    disk_full_detected = true;
                    break;
                }
                bq::util::log_device_console(bq::log_level::warning, "open indexed log file failed. path:%s, error:%" PRId32, absolute_file_path.c_str(), err);
                return;
            }
            need_open_new_file = !open_ok || file_size_limit_reached_;
            if (!need_open_new_file) {
                need_open_new_file |= (current_file_size_ > 0 && !parse_exist_log_file(parse_context));
            }
        }
        if (disk_full_detected) {
            return;
        }
        refresh_cache_write_head_size(is_recovery_enabled(), file_.abs_file_path());
        if (is_recovery_enabled()) {
            cache_write_head_->file_path_size_ = static_cast<uint32_t>(file_.abs_file_path().size());
            if (file_.abs_file_path().size() > 0) {
                memcpy(cache_write_head_->file_path_, file_.abs_file_path().c_str(), file_.abs_file_path().size());
            }
        }
        file_manager::instance().seek(file_, file_manager::seek_option::end, 0);
        on_file_open(current_file_size_ == 0);
    }

    void appender_file_base::clear_all_expired_files()
    {
        if (expire_time_ms_ == 0) {
            return;
        }
        auto dir_name = bq::file_manager::get_directory_from_path(config_file_name_);
        auto file_name = bq::file_manager::get_file_name_from_path(config_file_name_);
        const bq::string ext_name_with_dot = get_file_ext_name();

        bq::string path = TO_ABSOLUTE_PATH(dir_name, base_dir_type_);
        bq::array<bq::string> exist_files = bq::file_manager::get_sub_dirs_and_files_name(path);
        uint64_t current_epoch_ms = bq::platform::high_performance_epoch_ms();
        for (const bq::string& name : exist_files) {
            bq::string full_name_in_absolute_path = bq::file_manager::combine_path(path, name);
            if (!bq::file_manager::is_file(full_name_in_absolute_path)) {
                continue;
            }
            if (!parse_indexed_file_name(name, file_name, ext_name_with_dot)) {
                continue;
            }
            uint64_t last_m_time_ms = bq::file_manager::get_file_last_modified_epoch_ms(full_name_in_absolute_path);
            if (last_m_time_ms != 0 && last_m_time_ms + expire_time_ms_ <= current_epoch_ms) {
                bq::file_manager::instance().remove_file_or_dir(full_name_in_absolute_path);
            }
        }
    }

    void appender_file_base::clear_all_limit_files()
    {
        if (capacity_limit_ == 0) {
            return;
        }
        auto dir_name = bq::file_manager::get_directory_from_path(config_file_name_);
        auto file_name = bq::file_manager::get_file_name_from_path(config_file_name_);
        const bq::string ext_name_with_dot = get_file_ext_name();
        bq::string path = TO_ABSOLUTE_PATH(dir_name, base_dir_type_);
        bq::array<bq::string> exist_files = bq::file_manager::get_sub_dirs_and_files_name(path);

        bq::array<bq::tuple<uint64_t, bq::string, uint64_t>> sort_list;
        uint64_t file_sum_size = 0;
        for (const bq::string& name : exist_files) {
            bq::string full_name_in_absolute_path = bq::file_manager::combine_path(path, name);
            if (!bq::file_manager::is_file(full_name_in_absolute_path)) {
                continue;
            }
            if (!parse_indexed_file_name(name, file_name, ext_name_with_dot)) {
                continue;
            }
            uint64_t last_m_time_ms = bq::file_manager::get_file_last_modified_epoch_ms(full_name_in_absolute_path);
            uint64_t file_size = 0;
            int32_t file_size_result = bq::platform::get_file_size(full_name_in_absolute_path.c_str(), file_size);
            if (file_size_result != 0) {
                bq::util::log_device_console(log_level::error, "failed to get size of file:%s, error code:%" PRId32, full_name_in_absolute_path.c_str(), file_size_result);
                continue;
            }
            file_sum_size += static_cast<uint64_t>(file_size);
            sort_list.push_back(bq::make_tuple(last_m_time_ms, full_name_in_absolute_path, (uint64_t)file_size));
        }
        if (file_sum_size >= capacity_limit_) {
            if (sort_list.size() > 0) {
                qsort(&sort_list[0], sort_list.size(), sizeof(typename decltype(sort_list)::value_type), [](void const* v1, void const* v2) {
                    typename decltype(sort_list)::value_type const* value1 = (typename decltype(sort_list)::value_type const*)v1;
                    typename decltype(sort_list)::value_type const* value2 = (typename decltype(sort_list)::value_type const*)v2;
                    if (bq::get<0>(*value1) < bq::get<0>(*value2)) {
                        return -1;
                    } else if (bq::get<0>(*value1) == bq::get<0>(*value2)) {
                        return 0;
                    }
                    return 1;
                });
            }
            for (auto& cell : sort_list) {
                file_manager::instance().remove_file_or_dir(bq::get<1>(cell));
                file_sum_size -= bq::get<2>(cell);
                if (file_sum_size < capacity_limit_) {
                    break;
                }
            }
        }
    }

    void appender_file_base::parse_file_context::log_parse_fail_reason(const char* msg) const
    {
        bq::util::log_device_console(log_level::info, "failed to parse log file :\"%s\" , msg: %s", file_name_.c_str(), msg);
    }

}

#if defined(BQ_WIN)
#include "native_src_bq_common_platform_win64_includes_end.h"
#endif
