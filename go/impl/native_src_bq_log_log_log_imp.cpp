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
#include "native_src_bq_log_log_log_imp.h"
#include "native_src_bq_log_log_log_manager.h"
#include "native_src_bq_log_log_log_snapshot.h"
#include "native_src_bq_log_log_log_types.h"
#include "native_src_bq_log_log_log_record_reader.h"
#include "native_src_bq_log_log_appender_appender_console.h"
#include "native_src_bq_log_log_appender_appender_file_text.h"
#include "native_src_bq_log_log_appender_appender_file_compressed.h"
#include "native_src_bq_log_types_meta_meta_registry.h"
#include "native_src_bq_log_utils_log_utils.h"

namespace bq {

    class sync_buffer {
    private:
        bq::array<uint8_t, bq::aligned_allocator<uint8_t, 8>> buffer_;
        size_t default_buffer_size_;
#ifdef BQ_JAVA
        uint8_t* java_buffer_ptr_ = nullptr;
        size_t java_buffer_size_ = 0;
        jobjectArray java_buffer_obj_ = nullptr;
        int32_t java_buffer_offset_ = 0;
#endif

    public:
        sync_buffer()
            : default_buffer_size_(4 * 1024)
        {
        }
        ~sync_buffer()
        {
#if defined(BQ_JAVA)
            if (java_buffer_obj_) {
                bq::platform::remove_global_ref_async(java_buffer_obj_);
                java_buffer_obj_ = nullptr;
            }
#endif
        }
        void set_default_buffer_size(size_t default_buffer_size)
        {
            default_buffer_size_ = default_buffer_size;
        }
        bq_forceinline uint8_t* alloc_data(uint32_t size)
        {
            buffer_.fill_uninitialized(static_cast<size_t>(size));
            return buffer_.begin();
        }

#if defined(BQ_JAVA)
        java_buffer_info get_sync_buffer_info(JNIEnv* env, const log_buffer_write_handle& handle)
        {
            (void)handle;
            java_buffer_info result {};
            result.buffer_array_obj_ = nullptr;
            result.offset_store_ = &java_buffer_offset_;
            java_buffer_offset_ = 0;
            result.buffer_base_addr_ = nullptr;
            if (buffer_.size() == 0) {
                return result;
            }
            if (!java_buffer_obj_) {
                jobject byte_array_obj = env->NewObjectArray(2, env->FindClass("java/nio/ByteBuffer"), nullptr);
                java_buffer_obj_ = (jobjectArray)env->NewGlobalRef(byte_array_obj);
                auto offset_obj = bq::platform::create_new_direct_byte_buffer(env, &java_buffer_offset_, sizeof(java_buffer_offset_), false);
                env->SetObjectArrayElement(java_buffer_obj_, 1, offset_obj);
            }
            if (java_buffer_size_ != buffer_.capacity() || java_buffer_ptr_ != buffer_.begin()) {
                java_buffer_size_ = buffer_.capacity();
                java_buffer_ptr_ = buffer_.begin();
                env->SetObjectArrayElement(java_buffer_obj_, 0, bq::platform::create_new_direct_byte_buffer(env, java_buffer_ptr_, java_buffer_size_, false));
            }
            result.buffer_array_obj_ = java_buffer_obj_;
            result.buffer_base_addr_ = java_buffer_ptr_;
            return result;
        }
#endif

        const bq_forceinline uint8_t* get_aligned_data() const
        {
            return buffer_.begin();
        }
        bq_forceinline void recycle_data()
        {
            if (buffer_.capacity() > default_buffer_size_) {
                buffer_.clear();
                buffer_.set_capacity(default_buffer_size_, true);
            } else {
                buffer_.clear();
            }
        }
        bq_forceinline bool is_empty() const
        {
            return buffer_.is_empty();
        }
        bq_forceinline uint32_t get_used_data_size() const
        {
            return static_cast<uint32_t>(buffer_.size());
        }
    };
    BQ_TLS_NON_POD(sync_buffer, sync_buffer_)

    log_imp::log_imp()
        : id_(0)
        , thread_mode_(log_thread_mode::async)
        , buffer_(nullptr)
        , snapshot_(nullptr)
        , last_log_entry_epoch_ms_(0)
        , last_flush_io_epoch_ms_(0)
        , recover_status_(recover_status_enum::not_started)
        , recovery_appenders_need_begin_(false)
    {
    }

    log_imp::~log_imp()
    {
        clear();
    }

    bool log_imp::init(const bq::string& name, const property_value& config, const bq::array<bq::string>& category_names)
    {
        id_ = (uint64_t)reinterpret_cast<uintptr_t>(this);
        id_ ^= log_id_magic_number;
        const auto& log_config = config["log"];
        name_ = name;

        bq::platform::scoped_spin_lock lock(spin_lock_);

        // init thread_mode
        const auto& thread_mode_config = log_config["thread_mode"];
        if (thread_mode_config.is_string()) {
            if ("sync" == (bq::string)thread_mode_config) {
                thread_mode_ = log_thread_mode::sync;
            } else if ("async" == (bq::string)thread_mode_config) {
                thread_mode_ = log_thread_mode::async;
            } else if ("independent" == (bq::string)thread_mode_config) {
                thread_mode_ = log_thread_mode::independent;
            } else {
                util::log_device_console(bq::log_level::warning, "unrecognized thread mode:%s, use async instead.", ((bq::string)thread_mode_config).c_str());
            }
        }

        categories_name_array_ = category_names;
        // init categories mask
        {
            categories_mask_array_.fill_uninitialized(categories_name_array_.size());
            bq::log_utils::get_categories_mask_by_config(categories_name_array_, log_config["categories_mask"], categories_mask_array_);
            fast_level_words_.fill_uninitialized(categories_name_array_.size());
            memset(&fast_level_words_[0], 0, fast_level_words_.size() * sizeof(uint32_t));
        }

        // init print_stack_levels
        {
            bq::log_utils::get_log_level_bitmap_by_config(log_config["print_stack_levels"], print_stack_level_bitmap_);
        }

        {
            log_buffer_config buffer_config;
            buffer_config.log_name = name_;
            buffer_config.log_categories_name = categories_name_array_;
            if (log_config.is_object()) {
                if (log_config["buffer_size"].is_integral()) {
                    buffer_config.default_buffer_size = (uint32_t)log_config["buffer_size"];
                }
                if (log_config["recovery"].is_bool()) {
                    const bool recovery_requested = (bool)log_config["recovery"];
                    const recovery_capability capability = log_utils::get_recovery_capability();
                    if (recovery_requested && capability != recovery_capability::ready) {
                        // only safe when the instances can see each other, so warn instead of failing
                        util::log_device_console(log_level::warning,
                            "log %s: recovery needs %s and this platform has none, so recovery stays off",
                            name_.c_str(),
                            capability == recovery_capability::no_memory_map ? "a writable memory map" : "a cross-process file lock");
                    }
                    buffer_config.need_recovery = recovery_requested && capability == recovery_capability::ready;
                }
                if (log_config["buffer_policy_when_full"].is_string()) {
                    if (((bq::string)log_config["buffer_policy_when_full"]).equals_ignore_case("discard")) {
                        buffer_config.policy = log_memory_policy::discard_when_full;
                    } else if (((bq::string)log_config["buffer_policy_when_full"]).equals_ignore_case("block")) {
                        buffer_config.policy = log_memory_policy::block_when_full;
                    } else if (((bq::string)log_config["buffer_policy_when_full"]).equals_ignore_case("expand")) {
                        buffer_config.policy = log_memory_policy::auto_expand_when_full;
                    }
                }
                if (log_config["high_perform_mode_freq_threshold_per_second"].is_integral()) {
                    buffer_config.high_frequency_threshold_per_second = (uint64_t)(int64_t)log_config["high_perform_mode_freq_threshold_per_second"];
                    if (0 == buffer_config.high_frequency_threshold_per_second) {
                        buffer_config.high_frequency_threshold_per_second = UINT64_MAX;
                    }
                }
            }
            storage_ = log_storage::create(name_, buffer_config.need_recovery);
            buffer_config.storage = storage_.get();
            if (buffer_config.need_recovery && !storage_) {
                // no instance: same as mmap failure today, buffers fall back to heap
                buffer_config.need_recovery = false;
                util::log_device_console(log_level::warning, "log %s recovery disabled: no instance directory available", name_.c_str());
            }
            if (buffer_config.need_recovery && !bq::meta_registry::instance().enable_meta_records()) {
                util::log_device_console(log_level::warning, "fast log meta records unavailable, fast records of log %s can not be recovered", name_.c_str());
            }
            buffer_ = bq::util::aligned_new<bq::log_buffer>(alignof(bq::log_buffer), buffer_config);
        }
        // init appenders
        {
            const auto& all_apenders_config = config["appenders_config"];
            if (!all_apenders_config.is_object()) {
                util::log_device_console(bq::log_level::error, "create_log parse property failed, invalid appenders_config");
                return false;
            }

            auto appender_names = all_apenders_config.get_object_key_set();
            for (const auto& name_key : appender_names) {
                if (!add_appender(name_key, all_apenders_config[name_key])) {
                    // a log whose appenders are gone would look alive and write nothing
                    util::log_device_console(bq::log_level::error, "create log \"%s\" failed: appender \"%s\" config is invalid", name_.c_str(), name_key.c_str());
                    return false;
                }
            }
            refresh_merged_log_level_bitmap();
        }

        // init snapshot
        {
            const auto& snapshot_config = config["snapshot"];
            snapshot_ = new log_snapshot(this, snapshot_config);
        }
        worker_.init(thread_mode_, this);
        if (log_config["worker_interval_ms"].is_integral()) {
            // independent: this log's own worker; async: the public worker shared by all async logs
            auto interval_ms = (uint64_t)(int64_t)log_config["worker_interval_ms"];
            if (thread_mode_ == bq::log_thread_mode::independent) {
                worker_.set_process_interval_ms(interval_ms);
            } else if (thread_mode_ == bq::log_thread_mode::async) {
                bq::log_manager::instance().get_public_worker().set_process_interval_ms(interval_ms);
            }
        }
        if (thread_mode_ == log_thread_mode::independent) {
            worker_.start();
        }
        return true;
    }

    bool log_imp::reset_config(const property_value& config)
    {
        const auto& log_config = config["log"];
        const auto& all_apenders_config = config["appenders_config"];

        // Checked before anything is touched: the block below destroys the working appenders while
        // it swaps them out, so an unusable config would leave this log alive with none.
        {
            if (!all_apenders_config.is_object()) {
                util::log_device_console(bq::log_level::error, "reset log \"%s\" failed, invalid appenders_config", name_.c_str());
                return false;
            }
            auto appender_names = all_apenders_config.get_object_key_set();
            for (const auto& name_key : appender_names) {
                const auto& appender_config = all_apenders_config[name_key];
                if (appender_base::check_config(appender_config) == appender_base::config_check_result::reject) {
                    const bq::string type_str = ((bq::string)appender_config["type"]).trim();
                    util::log_device_console(bq::log_level::error,
                        "reset log \"%s\" failed: appender \"%s\" of type \"%s\" needs a non-empty \"file_name\" config",
                        name_.c_str(), name_key.c_str(), type_str.c_str());
                    return false;
                }
            }
        }

        // init print_stack_levels
        {
            bq::log_utils::get_log_level_bitmap_by_config(log_config["print_stack_levels"], print_stack_level_bitmap_);
        }

        // init or reset appenders
        {
            bq::platform::scoped_spin_lock lock(spin_lock_);
            decltype(recovery_appenders_) previous_recovery_appenders;
            if (recover_status_ == recover_status_enum::in_recovering) {
                previous_recovery_appenders = bq::move(recovery_appenders_);
            }
            flush_appenders_cache();
            flush_appenders_io();
            auto appender_names = all_apenders_config.get_object_key_set();
            decltype(appenders_list_) tmp_list = bq::move(appenders_list_);
            assert(appenders_list_.size() == 0);
            bq::array<bq::string> new_create_appender_names;
            for (const auto& name_key : appender_names) {
                auto old_iter = tmp_list.find_if([&name_key](const bq::unique_ptr<appender_base>& appender) {
                    return appender->get_name() == name_key;
                });
                if (old_iter != tmp_list.end()) {
                    if ((*old_iter)->reset(all_apenders_config[name_key])) {
                        appenders_list_.push_back(bq::move(*old_iter));
                        tmp_list.erase(old_iter);
                        continue;
                    }
                }
                new_create_appender_names.push_back(name_key);
            }
            if (recover_status_ == recover_status_enum::in_recovering) {
                for (decltype(appenders_list_)::size_type i = 0; i < appenders_list_.size(); ++i) {
                    for (decltype(previous_recovery_appenders)::size_type j = 0; j < previous_recovery_appenders.size(); ++j) {
                        if (appenders_list_[i].operator->() == previous_recovery_appenders[j]) {
                            recovery_appenders_.push_back(previous_recovery_appenders[j]);
                            break;
                        }
                    }
                }
            }
            tmp_list.clear();
            bool all_appenders_created = true;
            for (const auto& name : new_create_appender_names) {
                if (!add_appender(name, all_apenders_config[name])) {
                    // the check above accepted this config, so only a real creation failure gets here
                    all_appenders_created = false;
                }
            }
            if (recover_status_ == recover_status_enum::in_recovering) {
                recovery_appenders_need_begin_ = recovery_appenders_.size() != appenders_list_.size();
            }
            if (all_appenders_created) {
                bq::log_utils::get_categories_mask_by_config(categories_name_array_, log_config["categories_mask"], categories_mask_array_);
            }
            // A partial rebuild can also change appender indices, even if reset reports failure.
            refresh_merged_log_level_bitmap();
            if (!all_appenders_created) {
                return false;
            }
        }

        // init snapshot
        {
            const auto& snapshot_config = config["snapshot"];
            snapshot_->reset_config(snapshot_config);
        }
        return true;
    }

    void log_imp::set_config(const bq::string& config)
    {
        last_config_ = config;
    }

    bq::string& log_imp::get_config()
    {
        return last_config_;
    }

    bool log_imp::add_appender(const string& name, const bq::property_value& jobj)
    {
        const auto& type_obj = jobj["type"];
        const bq::string type_str = type_obj.is_string() ? ((string)type_obj).trim() : bq::string("");

        switch (appender_base::check_config(jobj)) {
        case appender_base::config_check_result::reject:
            util::log_device_console(bq::log_level::error,
                "add_appender failed, appender \"%s\" of type \"%s\" needs a non-empty \"file_name\" config",
                name.c_str(), type_str.c_str());
            return false;
        case appender_base::config_check_result::ignore:
            // a type this version does not know (raw_file was removed): skip it, the log is fine
            util::log_device_console(bq::log_level::warning, "bq log warning: appender \"%s\" ignored, unsupported type \"%s\"", name.c_str(), type_str.c_str());
            return true;
        default:
            break;
        }

        bq::unique_ptr<appender_base> appender;
        if (type_str.equals_ignore_case(appender_base::get_config_name_by_type(appender_base::appender_type::console))) {
            appender = bq::make_unique<appender_console>();
        } else if (type_str.equals_ignore_case(appender_base::get_config_name_by_type(appender_base::appender_type::text_file))) {
            appender = bq::make_unique<appender_file_text>();
        } else if (type_str.equals_ignore_case(appender_base::get_config_name_by_type(appender_base::appender_type::compressed_file))) {
            appender = bq::make_unique<appender_file_compressed>();
        } else {
            // check_config() accepted the type, so this is unreachable
            util::log_device_console(bq::log_level::warning, "bq log warning: appender \"%s\" ignored, unsupported type \"%s\"", name.c_str(), type_str.c_str());
            return true;
        }
        if (!appender->init(name, jobj, this)) {
            util::log_device_console(bq::log_level::error, "add_appender failed, appender \"%s\" of type \"%s\" could not be created", name.c_str(), type_str.c_str());
            return false;
        }
        appenders_list_.push_back(bq::move(appender));
        return true;
    }

    void log_imp::clear()
    {
        appender_routes_.clear();
        appenders_list_.clear();
        recovery_appenders_.clear();
        recovery_appenders_need_begin_ = false;
        categories_name_array_.clear();
        categories_name_array_.clear();
        name_.clear();
        merged_log_level_bitmap_.clear();
        no_stack_level_bitmap_.clear();
        if (buffer_) {
            bq::util::aligned_delete(buffer_);
        }
        storage_.reset();
        delete snapshot_;
        snapshot_ = nullptr;
        id_ = 0;
    }

    bq_forceinline void log_imp::log(const log_entry_handle& handle)
    {
        auto category_idx = handle.get_log_head().category_idx;
        if (categories_mask_array_.size() <= category_idx || categories_mask_array_[category_idx] == 0) {
            return;
        }
        for (decltype(appenders_list_)::size_type i = 0; i < appenders_list_.size(); i++) {
            appenders_list_[i]->log(handle);
        }
        if (snapshot_->is_enable()) {
            snapshot_->write_data(handle);
        }
    }

    bq_forceinline bool log_imp::prepare_live_chunk(bq::log_entry_handle& read_handle, uint64_t& current_epoch_ms, bool recovery_error)
    {
        BQ_LIKELY_IF(recover_status_ == recover_status_enum::recovered && !buffer_->is_current_reading_recovered())
        {
            current_epoch_ms = read_handle.get_log_head().timestamp_epoch;
            keep_timestamp_monotonic(read_handle.get_log_head());
            return true;
        }
        // Recovery validates the record and dispatches it to its own set of appenders.
        process_recovery_chunk(read_handle, current_epoch_ms, recovery_error);
        return false;
    }

    void log_imp::process_recovery_chunk(bq::log_entry_handle& read_handle, uint64_t& current_epoch_ms, bool recovery_error)
    {
        bool is_recovered_entry = false;
        BQ_UNLIKELY_IF(buffer_->is_current_reading_recovered())
        {
            if (!read_handle.validate()) {
                bq::util::log_device_console(bq::log_level::warning,
                    "bqlog: corrupted recovered log entry detected and dropped. "
                    "data_size=%" PRIu32 ", log=%s",
                    read_handle.data_size(), name_.c_str());
                return;
            }
        }

        current_epoch_ms = read_handle.get_log_head().timestamp_epoch;
        if (recover_status_ == recover_status_enum::not_started) {
            auto current_version = buffer_->get_current_reading_version();
            auto version = buffer_->get_version();
            if (current_version == version) {
                recover_status_ = recover_status_enum::recovered;
                for (decltype(appenders_list_)::size_type i = 0; i < appenders_list_.size(); i++) {
                    appenders_list_[i]->on_log_item_new_begin(read_handle);
                }
            } else {
                recover_status_ = recover_status_enum::in_recovering;
                recovery_appenders_.clear();
                for (decltype(appenders_list_)::size_type i = 0; i < appenders_list_.size(); ++i) {
                    if (appenders_list_[i]->on_log_item_recovery_begin(read_handle)) {
                        recovery_appenders_.push_back(appenders_list_[i].operator->());
                    }
                }
                recovery_appenders_need_begin_ = false;
                is_recovered_entry = true;
            }
        } else if (recover_status_ == recover_status_enum::in_recovering) {
            auto current_version = buffer_->get_current_reading_version();
            auto version = buffer_->get_version();
            if (current_version == version) {
                recover_status_ = recover_status_enum::recovered;
                for (decltype(recovery_appenders_)::size_type i = 0; i < recovery_appenders_.size(); ++i) {
                    recovery_appenders_[i]->on_log_item_recovery_end();
                }
                recovery_appenders_.clear();
                recovery_appenders_need_begin_ = false;
                for (decltype(appenders_list_)::size_type i = 0; i < appenders_list_.size(); i++) {
                    appenders_list_[i]->on_log_item_new_begin(read_handle);
                }
            } else {
                if (recovery_appenders_need_begin_) {
                    for (decltype(appenders_list_)::size_type i = 0; i < appenders_list_.size(); ++i) {
                        bool is_recovery_appender = false;
                        for (decltype(recovery_appenders_)::size_type j = 0; j < recovery_appenders_.size(); ++j) {
                            if (appenders_list_[i].operator->() == recovery_appenders_[j]) {
                                is_recovery_appender = true;
                                break;
                            }
                        }
                        if (!is_recovery_appender && appenders_list_[i]->on_log_item_recovery_begin(read_handle)) {
                            recovery_appenders_.push_back(appenders_list_[i].operator->());
                        }
                    }
                    recovery_appenders_need_begin_ = false;
                }
                is_recovered_entry = true;
            }
        }

        keep_timestamp_monotonic(read_handle.get_log_head());
        BQ_LIKELY_IF(!is_recovered_entry)
        {
            log(read_handle);
        }
        else
        {
            log_recovered(read_handle, recovery_error);
        }
    }

    void log_imp::log_recovered(const log_entry_handle& handle, bool recovery_error)
    {
        auto category_idx = handle.get_log_head().category_idx;
        if (!recovery_error && (categories_mask_array_.size() <= category_idx || categories_mask_array_[category_idx] == 0)) {
            return;
        }
        for (decltype(recovery_appenders_)::size_type i = 0; i < recovery_appenders_.size(); ++i) {
            if (recovery_error) {
                recovery_appenders_[i]->log_recovery_error(handle);
            } else {
                recovery_appenders_[i]->log(handle);
            }
        }
        if (snapshot_->is_enable()) {
            snapshot_->write_data(handle);
        }
    }

    const bq::string& log_imp::take_snapshot_string(const bq::string& time_zone_config)
    {
        return snapshot_->take_snapshot_string(time_zone_config);
    }

    void log_imp::release_snapshot_string()
    {
        snapshot_->release_snapshot_string();
    }

    const bq::string& log_imp::get_name() const
    {
        return name_;
    }

    void log_imp::refresh_merged_log_level_bitmap()
    {
        log_level_bitmap tmp;
        uint32_t& bitmap_value = *tmp.get_bitmap_ptr();
        for (decltype(appenders_list_)::size_type i = 0; i < appenders_list_.size(); ++i) {
            uint32_t bitmap = *(appenders_list_[i]->get_log_level_bitmap().get_bitmap_ptr());
            bitmap_value |= bitmap;
        }
        // make sure atomic
        merged_log_level_bitmap_ = tmp;
        no_stack_level_bitmap_ = log_level_bitmap(bitmap_value & ~*print_stack_level_bitmap_.get_bitmap_ptr());
        refresh_fast_level_words();
        refresh_appender_routes();
        refresh_batch_layout();
    }

    void log_imp::refresh_fast_level_words()
    {
        const uint32_t no_stack = *no_stack_level_bitmap_.get_bitmap_ptr();
        const uint32_t with_stack = *merged_log_level_bitmap_.get_bitmap_ptr() & *print_stack_level_bitmap_.get_bitmap_ptr();
        const uint32_t word = no_stack | (with_stack << BQ_LOG_LEVEL_WORD_STACK_SHIFT);
        for (decltype(fast_level_words_)::size_type i = 0; i < fast_level_words_.size(); ++i) {
            fast_level_words_[i] = (i < categories_mask_array_.size() && categories_mask_array_[i]) ? word : 0;
        }
    }

    void log_imp::refresh_appender_routes()
    {
        appender_routes_.clear();
        if (thread_mode_ == log_thread_mode::sync || appenders_list_.is_empty() || appenders_list_.size() > 8) {
            return;
        }
        // One bit per appender. Runtime enable changes do not require rebuilding these filters.
        appender_routes_.fill_uninitialized(categories_mask_array_.size());
        for (size_t category = 0; category < categories_mask_array_.size(); ++category) {
            auto& route = appender_routes_[category];
            route = {};
            if (!categories_mask_array_[category]) {
                continue;
            }
            for (size_t i = 0; i < appenders_list_.size(); ++i) {
                const auto& appender = *appenders_list_[i];
                if (category >= appender.categories_mask_array_.size() || !appender.categories_mask_array_[category]) {
                    continue;
                }
                for (uint32_t level = 0; level < route_level_count; ++level) {
                    if (appender.log_level_bitmap_.have_level(static_cast<log_level>(level))) {
                        route.targets_[level] |= static_cast<uint8_t>(1U << i);
                    }
                }
            }
        }
    }

    void log_imp::refresh_batch_layout()
    {
        layout_reuse_ = layout_reuse::none;
        if (appender_routes_.is_empty()) {
            return;
        }
        const time_zone* first_zone = nullptr;
        for (const auto& appender : appenders_list_) {
            if (appender->get_type() == appender_base::compressed_file) {
                continue;
            }
            const auto& zone = appender->time_zone_;
            if (first_zone) {
                if (first_zone->is_use_local_time() != zone.is_use_local_time()
                    || first_zone->get_offset_to_epoch_ms() != zone.get_offset_to_epoch_ms()
                    || first_zone->get_time_zone_str() != zone.get_time_zone_str()) {
                    layout_reuse_ = layout_reuse::none;
                    return;
                }
                layout_reuse_ = layout_reuse::entry;
            } else {
                first_zone = &zone;
                layout_reuse_ = layout_reuse::prefix;
            }
        }
    }

    bool log_imp::process(bool is_force_flush)
    {
#if defined(BQ_UNIT_TEST)
        if (test_consumer_paused_.load_acquire()) {
            return false;
        }
#endif
        constexpr uint64_t flush_io_min_interval_ms = 100;
        uint64_t current_epoch_ms = 0;
        _log_entry_head_def standard;
        bool did_work = false;
        // The manager holds the log list lock throughout processing. Only enable flags can change.
        const auto route_count = snapshot_->is_enable() ? 0 : appender_routes_.size();
        const auto* routes = route_count ? &appender_routes_[0] : nullptr;
        auto* appenders = appenders_list_.is_empty() ? nullptr : &appenders_list_[0];
        auto* first = appenders ? appenders[0].get() : nullptr;
        auto* second = appenders && appenders_list_.size() > 1 ? appenders[1].get() : nullptr;
        auto* batch_layout = first ? first->layout_ptr_ : nullptr;
        auto* shared_layout = route_count && layout_reuse_ == layout_reuse::entry ? batch_layout : nullptr;
        if (batch_layout) {
            batch_layout->begin_batch(route_count && layout_reuse_ != layout_reuse::none);
        }
        while (true) {
            auto read_chunk = buffer_->read_chunk();
            auto return_chunk = [this, &read_chunk]() { buffer_->return_read_chunk(read_chunk); };
            bq::scoped_exist_callback_helper<decltype(return_chunk)> scoped_read_chunk(return_chunk);
            if (read_chunk.result == enum_buffer_result_code::success) {
                did_work = true;
                bq::log_entry_handle log_item(read_chunk.data_addr, read_chunk.data_size);
                bool recovery_error = false;
                if (!log_record_reader::read(*buffer_, standard, log_item)) {
                    recovery_error = log_record_reader::make_recovery_error(*buffer_,
                        read_chunk.data_addr, read_chunk.data_size, recovery_error_data_, log_item);
                    if (!recovery_error) {
                        continue;
                    }
                }
                if (!prepare_live_chunk(log_item, current_epoch_ms, recovery_error)) {
                    continue;
                }
                const auto& head = log_item.get_log_head();
                if (head.category_idx >= route_count || head.level >= route_level_count) {
                    log(log_item);
                    continue;
                }
                uint32_t mask = routes[head.category_idx].targets_[head.level];
                if (shared_layout) {
                    shared_layout->begin_shared_entry();
                }
                if (mask & 1U) {
                    first->log_if_enabled(log_item);
                }
                if (mask & 2U) {
                    second->log_if_enabled(log_item);
                }
                mask &= ~3U;
                while (mask) {
                    appenders[bq_ctz64(mask)]->log_if_enabled(log_item);
                    mask &= mask - 1;
                }
                if (shared_layout) {
                    shared_layout->end_shared_entry();
                }
            } else if (read_chunk.result == enum_buffer_result_code::err_empty_log_buffer) {
                break;
            }
        }
        if (batch_layout) {
            batch_layout->end_batch();
        }
        if (0 == current_epoch_ms) {
            current_epoch_ms = bq::platform::high_performance_epoch_ms();
        }
        if (is_force_flush) {
            flush_appenders_cache();
            last_flush_io_epoch_ms_ = current_epoch_ms;
        } else {
            if (current_epoch_ms > last_flush_io_epoch_ms_ + flush_io_min_interval_ms) {
                flush_appenders_cache();
                last_flush_io_epoch_ms_ = current_epoch_ms;
            }
        }
        return did_work;
    }

    void log_imp::sync_process(bool is_force_flush)
    {
        bq::platform::scoped_spin_lock lock(spin_lock_);
        uint64_t current_epoch_ms = 0;
        if (!sync_buffer_.get().is_empty()) {
            bq::log_entry_handle log_item(sync_buffer_.get().get_aligned_data(), sync_buffer_.get().get_used_data_size());
            if (prepare_live_chunk(log_item, current_epoch_ms)) {
                log(log_item);
            }
            sync_buffer_.get().recycle_data();
        } else {
            current_epoch_ms = bq::platform::high_performance_epoch_ms();
        }
        constexpr uint64_t flush_io_min_interval_ms = 100;

        if (is_force_flush) {
            flush_appenders_cache();
            last_flush_io_epoch_ms_ = current_epoch_ms;
        } else {
            if (current_epoch_ms > last_flush_io_epoch_ms_ + flush_io_min_interval_ms) {
                flush_appenders_cache();
                last_flush_io_epoch_ms_ = current_epoch_ms;
            }
        }
    }

    uint8_t* log_imp::get_sync_buffer(uint32_t data_size)
    {
        return sync_buffer_.get().alloc_data(data_size);
    }

#if defined(BQ_JAVA)
    java_buffer_info log_imp::get_sync_java_buffer_info(JNIEnv* env, const log_buffer_write_handle& handle)
    {
        return sync_buffer_.get().get_sync_buffer_info(env, handle);
    }
#endif

    const bq::layout& log_imp::get_layout() const
    {
        return layout_;
    }

    void log_imp::flush_appenders_cache()
    {
        for (decltype(appenders_list_)::size_type i = 0; i < appenders_list_.size(); ++i) {
            switch (appenders_list_[i]->get_type()) {
            case appender_base::appender_type::text_file:
            case appender_base::appender_type::compressed_file:
                static_cast<bq::appender_file_base*>(appenders_list_[i].operator->())->flush_write_cache();
                break;
            default:
                break;
            }
        }
    }

    void log_imp::flush_appenders_io()
    {
        for (decltype(appenders_list_)::size_type i = 0; i < appenders_list_.size(); ++i) {
            switch (appenders_list_[i]->get_type()) {
            case appender_base::appender_type::text_file:
            case appender_base::appender_type::compressed_file:
                static_cast<bq::appender_file_base*>(appenders_list_[i].operator->())->flush_write_io();
                break;
            default:
                break;
            }
        }
    }

    uint32_t log_imp::get_categories_count() const
    {
        return (uint32_t)categories_name_array_.size();
    }

    const bq::string& log_imp::get_category_name_by_index(uint32_t index) const
    {
        return categories_name_array_[index];
    }

    const bq::array<bq::string>& log_imp::get_categories_name() const
    {
        return categories_name_array_;
    }

    void log_imp::set_appender_enable(const bq::string& appender_name, bool enable)
    {
        bq::platform::scoped_spin_lock lock(spin_lock_);
        auto star_list = appender_name.split("*");
        bool vague = (appender_name.find("*") != string::npos);
        for (auto iter = appenders_list_.begin(); iter != appenders_list_.end(); ++iter) {
            if (vague) {
                bool find = true;
                string temp_cell = (*iter)->get_name();
                for (auto& star : star_list) {
                    size_t index = temp_cell.find(star);
                    if (index == string::npos) {
                        find = false;
                        break;
                    } else {
                        size_t end_pos = index + star.size();
                        if (end_pos < temp_cell.size())
                            temp_cell = temp_cell.substr(end_pos, temp_cell.size() - end_pos);
                        else
                            temp_cell = "";
                    }
                }
                if (find) {
                    (*iter)->set_enable(enable);
                }
            } else if ((*iter)->get_name() == appender_name) {
                (*iter)->set_enable(enable);
            }
        }
    }

}
