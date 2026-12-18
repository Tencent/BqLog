/* Copyright (C) 2026 Tencent.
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
#include "native_include_bq_log_misc_bq_log_def.h"
#include "native_src_bq_log_types_buffer_normal_buffer.h"

#ifndef BQ_LOG_META_SEGMENT_SIZE
#define BQ_LOG_META_SEGMENT_SIZE (1024 * 1024)
#endif

#ifndef BQ_LOG_META_MAX_ENTRIES
#if defined(BQ_OHOS) || defined(BQ_ANDROID) || defined(BQ_IOS)
#define BQ_LOG_META_MAX_ENTRIES (4 * 1024)
#else
#define BQ_LOG_META_MAX_ENTRIES (64 * 1024)
#endif
#endif
#if BQ_LOG_META_MAX_ENTRIES < 1
#error "BQ_LOG_META_MAX_ENTRIES must be at least 1"
#endif

namespace bq {
    class instance_storage;
    struct log_global_vars;

    // Instance-level registry of fast log format metadata. All logs of a process share
    // one arena; recovered fast records resolve their format through the meta record files
    // written under <instance_root>/meta/<run_version>.mmap.
    // The registry lives in log_global_vars and is never destructed (its arena entries
    // are referenced by live records at any time; a small leak is accepted there).
    class meta_registry {
    public:
        static meta_registry& instance();

        // all fast paths (macro and fast_info) register here; returns the arena entry, nullptr on failure
        const fast_format_meta* register_format(const char* format, uint32_t format_size,
            uint8_t level, uint32_t category_idx, uint8_t format_type,
            const uint8_t* arg_types, uint16_t arg_count);

        uint32_t max_entries() const { return max_entries_; }

        // called by log_imp::init for the first recovery log, after instance_storage::acquire()
        bool enable_meta_records();
        bool is_meta_records_enabled() const;

        // resolved records of a previous run
        const fast_format_meta* resolve_recovered(uint16_t version, uint64_t arena_addr);

        // Keeps the clock's anchor in this run's meta records: a recovered fast record stores the raw counter.
        void save_clock_anchor(const bq::platform::fast_clock_anchor& anchor);
        // the last anchor a previous run saved; false when it saved none
        bool resolve_recovered_clock_anchor(uint16_t version, bq::platform::fast_clock_anchor& out_anchor);

        // builds the entry bytes for a format registration (fast_format_meta head + format string + arg types, align_8)
        static bool build_format_entry(const char* format, uint32_t format_size,
            uint8_t level, uint32_t category_idx, uint8_t format_type,
            const uint8_t* arg_types, uint16_t arg_count,
            bq::array<uint8_t>& out_bytes);

        // checksum / layout validation of a recovered or live entry
        static bool verify_entry(const fast_meta_head* entry, uint32_t available_size);

#if defined(BQ_UNIT_TEST)
        // registration count including deduped ones (1 per register_format call)
        uint32_t test_register_count() const { return test_register_count_.load_relaxed(); }
        // deduped entries in registration order
        size_t test_entry_count() const;
        void test_set_max_entries(uint32_t max_entries);
        // deletes expired meta record files under meta_dir() (normally done by enable_meta_records)
        void test_cleanup_expired();
        void test_flush_meta_records();
#endif

    private:
        struct arena_block {
            uint8_t* data;
            uint32_t size;
            uint32_t used;
        };

        BQ_PACK_BEGIN
        struct alignas(8) meta_record_head {
            uint64_t magic; // 0x42514C4F474D4554 ("BQLOGMET")
            uint32_t format_version; // 1
            uint16_t run_version;
            uint16_t segment_index;
            uint64_t run_serial;
            uint32_t committed_size; // bytes of entries after the head
            uint32_t reserved;
            // Segment 0 only: the run's latest clock anchor, 0 frequency when none. Reserved space until 2.8.4,
            // which writes zeros there and does not read it.
            uint64_t clock_counter;
            uint64_t clock_epoch_ns;
            uint64_t clock_frequency;
            uint64_t clock_checksum; // get_hash_64 of the three fields above
        } BQ_PACK_END
        static_assert(sizeof(meta_record_head) == 64, "meta record head size");
        static_assert(offsetof(meta_record_head, committed_size) == 24, "meta record head layout");
        static_assert(offsetof(meta_record_head, clock_counter) == 32, "meta record head layout");
        static_assert(offsetof(meta_record_head, clock_checksum) == 56, "meta record head layout");

        BQ_PACK_BEGIN
        struct alignas(8) meta_record_entry_head {
            uint64_t arena_addr;
            uint32_t entry_size; // 16 + meta record_size
            uint32_t reserved;
        } BQ_PACK_END
        static_assert(sizeof(meta_record_entry_head) == 16, "meta record entry head size");

        struct recovered_version {
            uint16_t version_;
            bool loaded_;
            bq::array<bq::unique_ptr<normal_buffer>> segments_;
            bq::hash_map<uint64_t, const fast_format_meta*> map_;
            bq::platform::fast_clock_anchor clock_anchor_; // frequency 0 when the run saved none
        };

        meta_registry() = default;
        // log_global_vars constructs the singleton member in place
        friend struct log_global_vars;

        uint8_t* arena_alloc(uint32_t size);
        const fast_format_meta* append_locked(const uint8_t* entry, uint32_t entry_size, uint64_t checksum);
        // writes one entry into the current meta record segments
        bool segment_append_locked(const fast_format_meta* entry);
        // on a run version change (only possible within one process in tests), closes
        // the current segment set and replays every registered entry into fresh
        // segments named for the new run, so records of that run can recover
        bool meta_records_sync_run_locked();
        bool meta_records_open_segment_locked(uint32_t min_capacity);
        void cleanup_expired_locked();
        recovered_version* load_version_locked(uint16_t version);
        static uint64_t clock_anchor_hash(const meta_record_head& head);
        static void write_clock_anchor(meta_record_head& head, const bq::platform::fast_clock_anchor& anchor);
        static bq::platform::fast_clock_anchor read_clock_anchor(const meta_record_head& head);

        bq::platform::spin_lock lock_;
        bq::array<arena_block> blocks_;
        bq::array<const fast_format_meta*> entries_; // registration order, for meta record replay
        bq::hash_map<uint64_t, bq::array<const fast_format_meta*>> index_; // checksum -> candidates
        uint32_t max_entries_ = BQ_LOG_META_MAX_ENTRIES;
        bool capacity_warning_printed_ = false;
        // meta records
        bool meta_records_enabled_ = false;
        uint16_t meta_records_run_version_ = 0; // run version the open segments belong to (0 = none)
        bq::array<bq::unique_ptr<normal_buffer>> meta_records_segments_;
        uint16_t meta_records_next_segment_index_ = 0;
        bq::platform::fast_clock_anchor clock_anchor_ = {};
        // recovered versions
        bq::array<bq::unique_ptr<recovered_version>> recovered_;

#if defined(BQ_UNIT_TEST)
        bq::platform::atomic<uint32_t> test_register_count_ { 0 };
#endif
    };
}
