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
#include "bq_common/bq_common.h"
#include "bq_log/log/appender/appender_base.h"
#include "bq_log/log/log_imp.h"
#include "bq_log/log/log_worker.h"

namespace bq {
    // One row per platform capability: the single place where the list and its BQ_HAS_* source live.
    struct platform_capability_row {
        const char* name_;
        uint32_t bit_;
        int32_t supported_;
    };

    // rows of what this build has, in report order; out_count receives the row count
    const platform_capability_row* platform_capability_rows(uint32_t& out_count);

    class log_manager {
    private:
        enum class phase {
            invalid,
            working,
            uninitialized
        };
        friend struct log_global_vars;

    private:
        log_manager();

    public:
        ~log_manager();
        static log_manager& instance();

    public:
        uint64_t create_log(bq::string log_name, const bq::string& config_content, const bq::array<bq::string>& category_names);

        bool reset_config(const bq::string& log_name, const bq::string& config_content);

        bool process_by_worker(log_imp* target_log, bool is_force_flush);

        uint32_t get_logs_count() const;

        log_imp* get_log_by_index(uint32_t index);

        bq_forceinline static log_imp* get_log_by_id(uint64_t log_id)
        {
            if (!log_id) {
                return nullptr;
            }
            log_id ^= log_id_magic_number;
            return reinterpret_cast<log_imp*>((uintptr_t)(log_id));
        }

        void force_flush_all();

        bool try_flush_all();

        void force_flush(uint64_t log_id);

#if defined(BQ_UNIT_TEST)
        // Destroys the log without consuming its buffer, leaving the memory maps as a crash would.
        void test_crash_log(uint64_t log_id);

        // Destroys the log's appenders without flushing them first, as instance teardown does.
        void test_teardown_appenders(uint64_t log_id);

        // force_flush skips sync logs; a test that needs one flushed at a known instant calls this.
        void test_force_flush(uint64_t log_id);
#endif

        bq_forceinline log_worker& get_public_worker()
        {
            return public_worker_;
        }

        void uninit();

        /// <summary>
        /// get the public layout which can only be used in public_worker
        /// </summary>
        /// <returns></returns>
        bq::layout& get_public_layout();

        void try_restart_worker(log_worker* worker_ptr);

        bq_forceinline bool has_pending_logs_write() const
        {
            return pending_logs_write_count_.load_relaxed() > 0;
        }

    private:
        class scoped_logs_write_lock {
        public:
            explicit scoped_logs_write_lock(log_manager& mgr)
                : mgr_(mgr)
            {
                mgr_.pending_logs_write_count_.fetch_add_acq_rel(1);
                uint32_t spins = 0;
                while (!mgr_.logs_lock_.try_write_lock()) {
                    if ((++spins & 63U) == 0U) {
                        bq::platform::thread::yield();
                    } else {
                        bq::platform::thread::cpu_relax();
                    }
                }
                mgr_.pending_logs_write_count_.fetch_sub_release(1);
            }

            ~scoped_logs_write_lock()
            {
                mgr_.logs_lock_.write_unlock();
            }

            scoped_logs_write_lock(const scoped_logs_write_lock&) = delete;
            scoped_logs_write_lock& operator=(const scoped_logs_write_lock&) = delete;

        private:
            log_manager& mgr_;
        };

    private:
        bq::platform::atomic<phase> phase_;
        bq::array_inline<bq::unique_ptr<log_imp>> log_imp_list_;
        bq::log_worker public_worker_;
        bq::layout public_layout_;
        bq::platform::spin_lock_rw_crazy logs_lock_;
        bq::platform::atomic<int32_t> pending_logs_write_count_;
        bq::platform::spin_lock uninit_lock_;
        bq::platform::atomic<int32_t> automatic_log_name_seq_;
    };
}
