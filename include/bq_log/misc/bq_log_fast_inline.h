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
#include "bq_common/bq_common_public_include.h"

namespace bq {
    BQ_MODULE_EXPORT_BEGIN
    namespace fast_inline {
        struct expected_layout {
            static constexpr uint32_t head_wt_reading_cursor_cache = 128;
            static constexpr uint32_t head_wt_writing_cursor_cache = 132;
            static constexpr uint32_t head_writing_cursor = 384;
            static constexpr uint32_t head_reading_cursor = 256;
            static constexpr uint32_t chunk_data_offset = 8;
            static constexpr uint32_t block_size_log2 = 3;
        };

        inline bool is_expected_layout(const bq::_api_fast_log_layout& layout)
        {
            typedef expected_layout e;
            return sizeof(void*) == 8 && layout.layout_version == BQ_FAST_LOG_LAYOUT_VERSION && layout.struct_size >= sizeof(layout)
                && layout.head_wt_reading_cursor_cache == e::head_wt_reading_cursor_cache
                && layout.head_wt_writing_cursor_cache == e::head_wt_writing_cursor_cache
                && layout.head_writing_cursor == e::head_writing_cursor && layout.head_reading_cursor == e::head_reading_cursor
                && layout.chunk_data_offset == e::chunk_data_offset && layout.block_size_log2 == e::block_size_log2;
        }

        struct thread_slot {
            bq::_api_fast_log_thread_state state_;
            uint64_t check_counter_; // the counter at which the block's reallocation request is looked at again
        };

        /// Singletons of one compiled module (an executable, DLL, .so or .dylib), not of the process:
        /// a process can hold several copies of BqLog and they must not share any of this. A template
        /// keeps it header-only under C++11 (no multiply-defined symbol) and still gives each module
        /// its own copy, which is what the address comparison against no_level relies on.
        template <typename T = void>
        struct fast_inline_state {
            /// the constant false that a thread slot's need_reallocate starts out pointing at
            static const bool allocate_mark;
            static const uint32_t no_level;
            static uint32_t layout_status; // 0 unknown, 1 ready, 2 unavailable
            // cold path only: serializes first-time site initialization; 0 = free
            static bq::platform::atomic_trivially_constructible<uint32_t> site_init_locks[32];
        };
        template <typename T>
        const bool fast_inline_state<T>::allocate_mark = false;
        template <typename T>
        const uint32_t fast_inline_state<T>::no_level = 0;
        template <typename T>
        uint32_t fast_inline_state<T>::layout_status = 0;
        template <typename T>
        bq::platform::atomic_trivially_constructible<uint32_t> fast_inline_state<T>::site_init_locks[32];

        // Function scope: a TLS static member of a class template gets an init guard on MSVC.
        inline thread_slot& get_thread_slot()
        {
            static BQ_TLS thread_slot slot = { { 0, nullptr, nullptr, &fast_inline_state<>::allocate_mark, 0, 0 }, 0 };
            return slot;
        }

        // A minimal spin lock for the public header: spin_lock and its cpu_relax live in src/, which
        // user code cannot reach, so the pause below is a copy of bq::platform::thread::cpu_relax().
        // The lock is hashed by site address, so concurrent initializations of different sites
        // rarely share one.
        bq_forceinline void site_init_pause()
        {
#if defined(BQ_MSVC) && defined(BQ_X86)
            _mm_pause();
#elif defined(BQ_MSVC) && defined(BQ_ARM)
            __yield();
#elif defined(BQ_MSVC)
            _ReadWriteBarrier();
#elif defined(BQ_ARM)
            __asm__ __volatile__("yield");
#else
            __asm__ __volatile__("pause");
#endif
        }

        class site_init_guard {
            bq::platform::atomic_trivially_constructible<uint32_t>& lock_;

        public:
            explicit site_init_guard(const void* site)
                : lock_(fast_inline_state<>::site_init_locks[((reinterpret_cast<uintptr_t>(site) >> 3) ^ (reinterpret_cast<uintptr_t>(site) >> 9)) & 31U])
            {
                while (lock_.exchange_acquire(1U) != 0U) {
                    while (lock_.load_relaxed() != 0U) {
                        site_init_pause();
                    }
                }
            }

            ~site_init_guard()
            {
                lock_.store_release(0U);
            }

            site_init_guard(const site_init_guard&) = delete;
            site_init_guard& operator=(const site_init_guard&) = delete;
        };

        // The site is packed: under -Waddress-of-packed-member a member's address is only taken through the struct's
        // own address plus its offset, which stays a byte pointer all the way to the cast helper.
        static_assert(offsetof(bq::_api_fast_log_site_handle, format_meta_addr) == 0, "fast log site ABI");
        static_assert(offsetof(bq::_api_fast_log_site_handle, buffer_id) == 8, "fast log site ABI");
        static_assert(offsetof(bq::_api_fast_log_site_handle, level_word) == 3 * sizeof(uint64_t) + sizeof(void*), "fast log site ABI");

        template <typename ATOMIC>
        bq_forceinline ATOMIC& site_field(const bq::_api_fast_log_site_handle& site, size_t offset)
        {
            return bq::__bq_macro_force_cast_ignore_alignment_warning<ATOMIC>(reinterpret_cast<const char*>(&site) + offset);
        }

        // level_word is the publication field of a fast site: the other fields are stored before it, and the slow
        // path reads them only after an acquire load of it returned the initialized value.
        bq_forceinline const uint32_t* load_level_word_acquire(const bq::_api_fast_log_site_handle& site)
        {
            return site_field<bq::platform::atomic<const uint32_t*>>(site, offsetof(bq::_api_fast_log_site_handle, level_word)).load_acquire();
        }

        // The inline path reads the site relaxed (an acquire is an ldapr per call on ARM). On the 64-bit targets it runs
        // on, the ring's store-release orders this read before the record is published, so the consumer still sees what
        // the initializing thread wrote before the site. A field read too early shows its initial value, which fails.
        bq_forceinline const uint32_t* load_level_word_relaxed(const bq::_api_fast_log_site_handle& site)
        {
            return site_field<bq::platform::atomic<const uint32_t*>>(site, offsetof(bq::_api_fast_log_site_handle, level_word)).load_relaxed();
        }

        bq_forceinline uint64_t load_meta_addr_relaxed(const bq::_api_fast_log_site_handle& site)
        {
            return site_field<bq::platform::atomic<uint64_t>>(site, offsetof(bq::_api_fast_log_site_handle, format_meta_addr)).load_relaxed();
        }

        bq_forceinline uint64_t load_buffer_id_relaxed(const bq::_api_fast_log_site_handle& site)
        {
            return site_field<bq::platform::atomic<uint64_t>>(site, offsetof(bq::_api_fast_log_site_handle, buffer_id)).load_relaxed();
        }

        bq_forceinline void store_level_word_release(bq::_api_fast_log_site_handle& site, const uint32_t* word)
        {
            site_field<bq::platform::atomic<const uint32_t*>>(site, offsetof(bq::_api_fast_log_site_handle, level_word)).store_release(word);
        }

        bq_forceinline void store_meta_addr_relaxed(bq::_api_fast_log_site_handle& site, uint64_t meta_addr)
        {
            site_field<bq::platform::atomic<uint64_t>>(site, offsetof(bq::_api_fast_log_site_handle, format_meta_addr)).store_relaxed(meta_addr);
        }

        bq_forceinline void store_buffer_id_relaxed(bq::_api_fast_log_site_handle& site, uint64_t buffer_id)
        {
            site_field<bq::platform::atomic<uint64_t>>(site, offsetof(bq::_api_fast_log_site_handle, buffer_id)).store_relaxed(buffer_id);
        }

        typedef bq::platform::atomic_trivially_constructible<uint32_t> cursor;

        bq_forceinline cursor& cursor_at(uint8_t* head, uint32_t offset)
        {
            return *reinterpret_cast<cursor*>(head + offset);
        }

        bq_forceinline void store_u32(uint8_t* address, uint32_t value)
        {
            memcpy(address, &value, sizeof(value));
        }

        inline void refresh_thread_slot()
        {
            uint32_t& status = fast_inline_state<>::layout_status;
            if (status == 0) {
                bq::_api_fast_log_layout layout = {};
                status = (bq::api::__api_fast_log_get_layout(&layout, BQ_FAST_LOG_LAYOUT_VERSION) && is_expected_layout(layout)) ? 1U : 2U;
            }
            if (status != 1) {
                return;
            }
            bq::api::__api_fast_log_bind_thread_state(&get_thread_slot().state_);
        }

        // 0 written, 1 written and the consumer should be woken, -1 take the slow path
        //
        // META says where the record's meta address comes from: the macro path already holds it in a
        // register (by value), the fast_info path reads it from the site only when the head is
        // stored, which keeps fewer values live across the resync check.
        struct fast_meta_by_value {
            uint64_t addr;
            bq_forceinline uint64_t get() const { return addr; }
        };

        // fast_info: the site publishes meta_addr | (enabled level mask) in one field, and the
        // record head stores that raw value (the level bits survive; every consumer masks them off
        // with fast_meta_addr_mask()). The field is read again here, at head store time, rather than
        // reusing the load that gated the branch: the two reads of one atomic object must agree
        // (read-read coherence), so the second load cannot observe an address different from the
        // one the branch accepted.
        struct fast_meta_by_site_v {
            const uint64_t* v;
            bq_forceinline uint64_t get() const
            {
                return BQ_PACK_ACCESS_BY_TYPE(*v, bq::platform::atomic<uint64_t>).load_relaxed();
            }
        };

        // Like fast_meta_by_ptr, but holds the site instead of a pointer to one of its packed
        // members: the macro's site is a packed struct, so &site.format_meta_addr warns under
        // -Waddress-of-packed-member. Reading the field through the site pointer keeps the load
        // late (at head store time) exactly as by_ptr does.
        struct fast_meta_by_site {
            const bq::_api_fast_log_site_handle* site;
            bq_forceinline uint64_t get() const
            {
                return load_meta_addr_relaxed(*site);
            }
        };

        // 256 bytes ahead: hides taking a ring line back from the consumer's core, and requests the read cursor's
        // line before the half-full edge needs it.
        BQ_INLINE_CONSTEXPR uint32_t prefetch_ahead_blocks = 32;
#if defined(BQ_X86)
        bq_forceinline void prefetch_ring_write(const uint8_t* blocks, uint32_t count, uint32_t index, uint32_t used)
        {
            bq::bq_prefetch_write(blocks + (static_cast<size_t>((index + used + prefetch_ahead_blocks) & (count - 1)) << expected_layout::block_size_log2));
        }
#else
        // On Apple silicon (128-byte lines) an unconditional prfm pstl1keep per record issues several prefetches to
        // the same line and hurts latency, while turning it off altogether stalls tight no-argument rings on RFO;
        // issuing once when the record crosses a cache-line boundary keeps both the throughput and the latency.
#if defined(BQ_APPLE)
        BQ_INLINE_CONSTEXPR uint32_t prefetch_line_blocks = 128U >> expected_layout::block_size_log2;
#else
        BQ_INLINE_CONSTEXPR uint32_t prefetch_line_blocks = 64U >> expected_layout::block_size_log2;
#endif
        bq_forceinline void prefetch_ring_write(const uint8_t* blocks, uint32_t count, uint32_t index, uint32_t used)
        {
            if (((index ^ (index + used)) & ~(prefetch_line_blocks - 1U)) != 0U) {
                bq::bq_prefetch_write(blocks + (static_cast<size_t>((index + used + prefetch_ahead_blocks) & (count - 1)) << expected_layout::block_size_log2));
            }
        }
#endif
        // How often a call looks at the consumer's block reallocation request: about 15 us at 4 GHz, 3 ms at 24 MHz.
        BQ_INLINE_CONSTEXPR uint64_t check_interval_ticks = UINT64_C(1) << 16;
        // keeps the two flag bits of the record's first word free for every counter stored
        BQ_INLINE_CONSTEXPR uint64_t max_check_counter = bq::log_head_counter_flag - check_interval_ticks;

        template <typename META, typename FILL>
        bq_forceinline int32_t write(uint64_t buffer_id, const META& meta, uint32_t args_size, const FILL& fill)
        {
            typedef expected_layout l;
            thread_slot& slot = get_thread_slot();
            const bq::_api_fast_log_thread_state& state = slot.state_;
            BQ_UNLIKELY_IF(~state.buffer_key != buffer_id)
            {
                return -1;
            }
            // read first, so its latency overlaps the loads below; the consumer converts it to epoch milliseconds
            uint64_t counter;
            BQ_UNLIKELY_IF(!bq::platform::fast_clock_read_counter(counter))
            {
                return -1;
            }
            BQ_UNLIKELY_IF(counter >= slot.check_counter_)
            {
                BQ_UNLIKELY_IF(*state.need_reallocate || counter >= max_check_counter)
                {
                    return -1;
                }
                slot.check_counter_ = counter + check_interval_ticks;
            }
            uint8_t* head = state.siso_head;
            uint8_t* blocks = state.siso_units;
            const uint32_t count = state.unit_count;
            // separate loads: a fused ldp stalls on the previous record's cursor store
            const uint32_t write_cursor = cursor_at(head, l::head_wt_writing_cursor_cache).load_relaxed();
            uint32_t read_cursor_cache = cursor_at(head, l::head_wt_reading_cursor_cache).load_relaxed();
            const uint32_t record_size = static_cast<uint32_t>(sizeof(bq::log_head_fast_def)) + args_size;
            const uint32_t need = (record_size + l::chunk_data_offset + (1U << l::block_size_log2) - 1) >> l::block_size_log2;
            const uint32_t index = write_cursor & (count - 1);
            uint8_t* chunk = blocks + (static_cast<size_t>(index) << l::block_size_log2);
            uint8_t* record = chunk + l::chunk_data_offset;
            uint32_t used = need;
            BQ_UNLIKELY_IF(count - index < need)
            {
                // as siso_ring_buffer::alloc_write_chunk: the head keeps the tail blocks, the record starts at block 0
                used = count - index + ((record_size + (1U << l::block_size_log2) - 1) >> l::block_size_log2);
                record = blocks;
            }
            uint32_t free_space = read_cursor_cache + count - write_cursor;
            BQ_UNLIKELY_IF(free_space < used)
            {
                // the cache can be a whole lap old: reload it here, as alloc_write_chunk does, rather than
                // sending a record that fits to the slow path
                read_cursor_cache = cursor_at(head, l::head_reading_cursor).load_acquire();
                cursor_at(head, l::head_wt_reading_cursor_cache).store_relaxed(read_cursor_cache);
                free_space = read_cursor_cache + count - write_cursor;
                BQ_UNLIKELY_IF(free_space < used)
                {
                    return -1;
                }
            }
            // a site read relaxed can still show its initial meta address
            const uint64_t meta_addr = meta.get();
            BQ_UNLIKELY_IF(meta_addr == 0)
            {
                return -1;
            }
            prefetch_ring_write(blocks, count, index, used);
            // one 8 byte store: the block count and the size sit side by side in the chunk head
            const uint32_t chunk_head[2] = { used, record_size };
            memcpy(chunk, chunk_head, sizeof(chunk_head));
            bq::log_head_fast_def record_head;
            record_head.timestamp_epoch = bq::log_head_base_def::set_fast_counter(counter);
            record_head.format_meta_addr = meta_addr;
            memcpy(record, &record_head, sizeof(record_head));
            fill(record + sizeof(bq::log_head_fast_def));
            const uint32_t new_cursor = write_cursor + used;
            cursor_at(head, l::head_wt_writing_cursor_cache).store_relaxed(new_cursor);
            cursor_at(head, l::head_writing_cursor).store_release(new_cursor);
            // same edge-triggered rule as siso_ring_buffer::alloc_write_chunk (half_unit_count is count / 2). Where
            // ring prefetch is on, the read cursor's line, owned by the consumer, is requested before the edge needs it.
            const uint32_t to_half = free_space - (count >> 1) - 1;
            BQ_UNLIKELY_IF(to_half < used + prefetch_ahead_blocks)
            {
                BQ_LIKELY_IF(to_half >= used)
                {
                    bq::bq_prefetch_read(head + l::head_reading_cursor);
                    return 0;
                }
                const uint32_t read_cursor = cursor_at(head, l::head_reading_cursor).load_acquire();
                cursor_at(head, l::head_wt_reading_cursor_cache).store_relaxed(read_cursor);
                return ((new_cursor - read_cursor) << 1) >= count ? 1 : 0;
            }
            return 0;
        }
    }
    BQ_MODULE_EXPORT_END
}
