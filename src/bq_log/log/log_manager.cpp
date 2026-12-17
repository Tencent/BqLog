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

#include "bq_log/log/log_manager.h"
#include "bq_log/global/log_vars.h"
#include "bq_log/log/log_worker.h"

namespace bq {
    const platform_capability_row* platform_capability_rows(uint32_t& out_count)
    {
        static const platform_capability_row rows[] = {
            { "mmap", platform_capability::memory_map, BQ_HAS_MMAP },
            { "multi_process", platform_capability::multi_process, BQ_HAS_MULTI_PROCESS },
            { "file_lock", platform_capability::cross_process_file_lock, BQ_HAS_CROSS_PROCESS_FILE_LOCK },
            { "crash_handler", platform_capability::crash_handler, BQ_HAS_CRASH_HANDLER },
            { "backtrace", platform_capability::backtrace, BQ_HAS_BACKTRACE },
            { "dirent", platform_capability::dirent, BQ_HAS_DIRENT },
            { "thread_name", platform_capability::thread_name, BQ_HAS_THREAD_NAME },
            { "default_base_dir", platform_capability::default_base_dir, BQ_HAS_DEFAULT_BASE_DIR },
            { "user_counter", platform_capability::user_counter, BQ_HAS_USER_COUNTER },
        };
        out_count = static_cast<uint32_t>(sizeof(rows) / sizeof(rows[0]));
        return rows;
    }

    log_manager::log_manager()
    {
        phase_ = phase::invalid;
        pending_logs_write_count_ = 0;
        automatic_log_name_seq_ = 0;
        assert(bq::util::is_little_endian() && "Only Little-Endian is Supported!");
        public_worker_.init(log_thread_mode::async, nullptr);
        public_worker_.start();
        phase_ = phase::working;
#if !defined(NDEBUG)
        bq::util::log_device_console(log_level::info, "log_manager is constructed");
#endif
        {
            bq::string base_dir;
            const bool base_dir_ready = bq::platform::try_get_base_dir(0, base_dir);
            uint32_t capability_count = 0;
            const platform_capability_row* rows = platform_capability_rows(capability_count);
            bq::string report;
            for (uint32_t i = 0; i < capability_count; ++i) {
                char item[64];
                snprintf(item, sizeof(item), "%s=%" PRId32 "%s", rows[i].name_, rows[i].supported_, (i + 1 < capability_count) ? " " : "");
                report += item;
            }
            bq::util::log_device_console(log_level::info, "platform capabilities: %s base_dir=%s", report.c_str(), base_dir_ready ? base_dir.c_str() : "<unset>");
        }
    }

    log_manager& log_manager::instance()
    {
        return log_global_vars::get().log_manager_inst_;
    }

    log_manager::~log_manager()
    {
        uninit();
        bq::util::log_device_console(log_level::info, "log_manager is destructed");
    }

    uint64_t log_manager::create_log(bq::string log_name, const bq::string& config_content, const bq::array<bq::string>& category_names)
    {
        auto config_obj = bq::property_value::create_from_string(config_content);
        if (config_obj.is_null()) {
            util::log_device_console(bq::log_level::error, "create_log parse property failed, config content:%s", config_content.c_str());
            return 0;
        }

        scoped_logs_write_lock scoped_lock(*this);
        auto current_phase = phase_.load();

        switch (current_phase) {
        case phase::invalid:
            util::log_device_console(bq::log_level::error, "you can not create log before BqLog initing!");
            return 0;
        case phase::working:
            break;
        case phase::uninitialized:
            util::log_device_console(bq::log_level::error, "you can not create log after BqLog is uninited!");
            return 0;
        default:
            break;
        }

        if (!log_name.is_empty()) {
            decltype(log_imp_list_)::iterator exist_iter = log_imp_list_.end();
            for (decltype(log_imp_list_)::iterator it = log_imp_list_.begin(); it != log_imp_list_.end(); ++it) {
                if ((*it) && (*it)->get_name() == log_name) {
                    exist_iter = it;
                    break;
                }
            }
            if (exist_iter != log_imp_list_.end()) {
                // check category change
                bool categories_changed = false;
                if (category_names.size() != (*exist_iter)->get_categories_count()) {
                    categories_changed = true;
                } else {
                    auto count = category_names.size();
                    for (size_t i = 0; i < count; ++i) {
                        if (category_names[i] != (*exist_iter)->get_category_name_by_index((uint32_t)i)) {
                            categories_changed = true;
                            break;
                        }
                    }
                }
                if (categories_changed) {
                    assert(false && "categories can not been changed during runtime, please check the generated categories file for all the wrappers");
                }
                if (!(*exist_iter)->reset_config(config_obj)) {
                    // the log that already exists keeps its previous config and appenders
                    return 0;
                }
                return (*exist_iter).get()->id();
            }
        }

        if (log_name.is_empty()) {
            // assign a new log_name
            while (true) {
                auto new_seq = automatic_log_name_seq_.add_fetch_relaxed(1);
                char tmp[64];
                snprintf(tmp, sizeof(tmp), "AutoBqLog_%" PRId32, new_seq);
                bq::string random_log_name = tmp;
                for (decltype(log_imp_list_)::iterator it = log_imp_list_.begin(); it != log_imp_list_.end(); ++it) {
                    if ((*it) && (*it)->get_name() == random_log_name) {
                        continue;
                    }
                }
                log_name = bq::move(random_log_name);
                break;
            }
        }

        bq::unique_ptr<log_imp> log = bq::make_unique<log_imp>();
        if (!log->init(log_name, config_obj, category_names)) {
            return 0;
        }
        log->set_config(config_content);
        log_imp_list_.push_back(bq::move(log));
        return log_imp_list_[log_imp_list_.size() - 1].get()->id();
    }

    bool log_manager::reset_config(const bq::string& log_name, const bq::string& config_content)
    {
        auto config_obj = bq::property_value::create_from_string(config_content);
        if (config_obj.is_null()) {
            util::log_device_console(bq::log_level::error, "create_log parse property failed, config content:%s", config_content.c_str());
            return 0;
        }
        if (log_name.is_empty()) {
            util::log_device_console(bq::log_level::error, "create_log parse property failed, valid log name is not found, log_name:%s, config content:%s", log_name.c_str(), config_content.c_str());
            return 0;
        }

        scoped_logs_write_lock scoped_lock(*this);
        auto current_phase = phase_.load();

        switch (current_phase) {
        case phase::invalid:
            util::log_device_console(bq::log_level::error, "you can not reset log config before BqLog initing!");
            return 0;
        case phase::working:
            break;
        case phase::uninitialized:
            util::log_device_console(bq::log_level::error, "you can not reset log config after BqLog is uninited!");
            return 0;
        default:
            break;
        }
        for (decltype(log_imp_list_)::iterator it = log_imp_list_.begin(); it != log_imp_list_.end(); ++it) {
            if ((*it) && (*it)->get_name() == log_name) {
                // a rejected config leaves the log as it was, so report what reset_config() decided
                const bool reset_ok = (*it)->reset_config(config_obj);
                if (reset_ok) {
                    (*it)->set_config(config_content);
                }
                return reset_ok;
            }
        }
        return false;
    }

    bool log_manager::process_by_worker(log_imp* target_log, bool is_force_flush)
    {
        if (!is_force_flush) {
            while (pending_logs_write_count_.load_acquire() > 0) {
                if (phase::working != phase_.load(bq::platform::memory_order::relaxed)) {
                    return false;
                }
                bq::platform::thread::yield();
            }
        }
        bq::platform::scoped_spin_lock_read_crazy scoped_lock(logs_lock_);
        if (phase::working != phase_.load(bq::platform::memory_order::relaxed)) {
            return false;
        }
        bool did_work = false;
        if (target_log) {
            did_work = target_log->process(is_force_flush);
        } else {
            for (decltype(log_imp_list_)::size_type i = 0; i < log_imp_list_.size(); ++i) {
                if (!is_force_flush && has_pending_logs_write()) {
                    break;
                }
                auto& log_impl = log_imp_list_[i];
                if (log_impl->get_thread_mode() == log_thread_mode::async) {
                    did_work = log_imp_list_[i]->process(is_force_flush) || did_work;
                }
            }
        }
        return did_work;
    }

    void log_manager::force_flush_all()
    {
        scoped_logs_write_lock scoped_lock(*this);
        scoped_thread_check_disable disable_helper;
        (void)disable_helper;
        for (decltype(log_imp_list_)::size_type i = 0; i < log_imp_list_.size(); ++i) {
            auto& log_impl = log_imp_list_[i];
            if (log_impl->get_thread_mode() != log_thread_mode::sync) {
                log_impl->process(true);
            }
        }
    }

    bool log_manager::try_flush_all()
    {
        bq::platform::scoped_try_spin_lock_write_crazy scoped_lock(logs_lock_);
        if (!scoped_lock.owns_lock()) {
            return false;
        }
        scoped_thread_check_disable disable_helper;
        (void)disable_helper;
        for (decltype(log_imp_list_)::size_type i = 0; i < log_imp_list_.size(); ++i) {
            auto& log_impl = log_imp_list_[i];
            if (log_impl->get_thread_mode() != log_thread_mode::sync) {
                log_impl->process(true);
            }
        }
        return true;
    }

    void log_manager::force_flush(uint64_t log_id)
    {
        log_imp* log = get_log_by_id(log_id);
        if (!log) {
            return;
        }
        switch (log->get_thread_mode()) {
        case log_thread_mode::sync:
            // Nothing pending, for the reason given in force_flush_all.
            break;
        case log_thread_mode::async:
        case log_thread_mode::independent: {
            scoped_logs_write_lock scoped_lock(*this);
            scoped_thread_check_disable disable_helper;
            (void)disable_helper;
            log->process(true);
        } break;
        default:
            break;
        }
    }

#if defined(BQ_UNIT_TEST)
    void log_manager::test_crash_log(uint64_t log_id)
    {
        log_imp* log = get_log_by_id(log_id);
        // an independent worker would be restarted by its watch dog when stopped here
        if (!log || log->get_thread_mode() != log_thread_mode::async) {
            assert(false && "test_crash_log supports async logs only");
            return;
        }
        bq::platform::scoped_spin_lock_write_crazy scoped_lock(logs_lock_);
        for (decltype(log_imp_list_)::size_type i = 0; i < log_imp_list_.size(); ++i) {
            if (log_imp_list_[i].get() == log) {
                log_imp_list_.erase(log_imp_list_.begin() + static_cast<ptrdiff_t>(i));
                return;
            }
        }
    }

    void log_manager::test_teardown_appenders(uint64_t log_id)
    {
        log_imp* log = get_log_by_id(log_id);
        if (!log) {
            return;
        }
        bq::platform::scoped_spin_lock_write_crazy scoped_lock(logs_lock_);
        log->test_teardown_appenders();
    }

    void log_manager::test_force_flush(uint64_t log_id)
    {
        log_imp* log = get_log_by_id(log_id);
        if (!log) {
            return;
        }
        bq::platform::scoped_spin_lock_write_crazy scoped_lock(logs_lock_);
        log->sync_process(true);
    }
#endif
    void log_manager::uninit()
    {
        bq::platform::scoped_spin_lock_read_crazy scoped_lock(logs_lock_);
        bq::platform::scoped_spin_lock scoped_lock_uninit(uninit_lock_);
        // avoid worker thread call console callback which may cause dead lock when main thread is calling this method(for example, in Unity)
        appender_console::register_console_callback(nullptr);
        phase expected_phase = phase::working;
        if (!phase_.compare_exchange_strong(expected_phase, phase::uninitialized)) {
            return;
        }
        public_worker_.cancel();
        public_worker_.awake();
        public_worker_.join();
        for (auto& log_imp : log_imp_list_) {
            if (log_imp->get_thread_mode() == log_thread_mode::independent) {
                log_imp->worker_.cancel();
                log_imp->worker_.awake();
            }
        }
        for (auto& log_imp : log_imp_list_) {
            if (log_imp->get_thread_mode() == log_thread_mode::independent) {
                log_imp->worker_.join();
            }
        }
        bq::util::log_device_console(log_level::info, "BqLog is uninited!");
    }

    bq::layout& log_manager::get_public_layout()
    {
        return public_layout_;
    }

    void log_manager::try_restart_worker(log_worker* worker_ptr)
    {
        if (phase_.load(bq::platform::memory_order::acquire) != phase::working) {
            return;
        }
        bq::platform::scoped_spin_lock scoped_lock(uninit_lock_);
        if (phase_.load(bq::platform::memory_order::acquire) != phase::working) {
            return;
        }
        bq::util::log_device_console(bq::log_level::warning, "thread id:%" PRIu64 ", name:%s was terminated, try restart it!", worker_ptr->get_thread_id(), worker_ptr->get_thread_name().c_str());
        auto thread_mode = worker_ptr->get_thread_mode();
        auto target_log = worker_ptr->get_log_target();
        auto process_interval_ms = worker_ptr->get_process_interval_ms();
        bq::object_destructor<log_worker>::destruct(worker_ptr);
        bq::object_constructor<log_worker>::construct(worker_ptr);
        worker_ptr->init(thread_mode, target_log);
        worker_ptr->set_process_interval_ms(process_interval_ms);
#if defined(BQ_LOG_BUFFER_DEBUG)
        if (thread_mode == log_thread_mode::independent) {
            if (target_log && target_log->buffer_) {
                target_log->buffer_->debug_reset_read_thread();
            }
        } else if (thread_mode == log_thread_mode::async) {
            bq::platform::scoped_try_spin_lock_read_crazy try_lock(logs_lock_);
            if (try_lock.owns_lock()) {
                for (decltype(log_imp_list_)::size_type i = 0; i < log_imp_list_.size(); ++i) {
                    auto& log_impl = log_imp_list_[i];
                    if (log_impl && log_impl->get_thread_mode() == log_thread_mode::async && log_impl->buffer_) {
                        log_impl->buffer_->debug_reset_read_thread();
                    }
                }
            }
        }
#endif
        worker_ptr->start();
    }

    uint32_t log_manager::get_logs_count() const
    {
        return (uint32_t)log_imp_list_.size();
    }

    log_imp* log_manager::get_log_by_index(uint32_t index)
    {
        bq::platform::scoped_spin_lock_read_crazy scoped_lock(logs_lock_);
        if (index < (uint32_t)log_imp_list_.size()) {
            return log_imp_list_[index].get();
        }
        return nullptr;
    }
}
