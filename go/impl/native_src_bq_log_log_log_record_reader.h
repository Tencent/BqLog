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
#include "native_src_bq_log_log_log_types.h"
#include "native_src_bq_log_types_buffer_log_buffer.h"

namespace bq {
    // Builds the standard head of fast records (arguments stay in place) and attaches the HP block's owner thread.
    class log_record_reader {
        static const log_thread_info* get_block_thread_info(const log_buffer& buffer)
        {
            const log_thread_info* info = buffer.get_current_reading_thread_info();
            return (info && info->thread_name_len_ <= MAX_THREAD_NAME_LEN) ? info : nullptr;
        }

    public:
        static bool is_fast_record(const uint8_t* data, uint32_t size)
        {
            return size >= sizeof(uint64_t)
                && log_head_base_def::is_fast(*reinterpret_cast<const uint64_t*>(data));
        }

        static bool make_recovery_error(log_buffer& buffer, const uint8_t* data, uint32_t size,
            bq::array<uint8_t, bq::aligned_allocator<uint8_t, 8>>& converted_data, log_entry_handle& output);

        // The caller keeps the reconstructed head alive until the entry has been consumed.
        static bq_forceinline bool read(log_buffer& buffer, _log_entry_head_def& standard, log_entry_handle& output)
        {
            const auto* data = output.data();
            const uint32_t size = output.data_size();
            if (!is_fast_record(data, size)) {
                if (size < sizeof(_log_entry_head_def) || output.has_inline_ext_info()) {
                    return true;
                }
                const log_thread_info* owner = get_block_thread_info(buffer);
                if (!owner) {
                    return false;
                }
                output.get_log_head().log_thread_id = owner->thread_id_;
                output.set_external_ext_head(reinterpret_cast<const _log_entry_ext_head_def*>(&owner->thread_name_len_));
                return true;
            }
            if (size < sizeof(log_head_fast_def)) {
                return false;
            }
            const auto& head = *reinterpret_cast<const log_head_fast_def*>(data);
            const log_thread_info* thread = get_block_thread_info(buffer);
            if (!thread) {
                return false;
            }
            const uint16_t version = buffer.get_current_reading_version();
            const fast_format_meta* format = nullptr;
            // the low bits of the address carry the fast_info enabled-level mask
            const uint64_t meta_addr = head.format_meta_addr & ~bq::fast_meta_addr_mask();
            if (version == buffer.get_version()) {
                format = reinterpret_cast<const fast_format_meta*>(static_cast<uintptr_t>(meta_addr));
            } else {
                // resolve_fast_log_meta already returns the meta pointer; no cast needed
                format = buffer.resolve_fast_log_meta(version, meta_addr);
            }
            if (!format || format->head.kind != fast_meta_kind::format) {
                return false;
            }
            const uint8_t* args = data + sizeof(head);
            const uint32_t args_size = size - static_cast<uint32_t>(sizeof(head));
            if (buffer.is_current_reading_recovered() && !validate_fast_args(*format, args, args_size)) {
                return false;
            }
            standard.timestamp_epoch = buffer.get_fast_record_epoch_ms(head.timestamp_epoch);
            standard.ext_info_offset = 0;
            standard.category_idx = format->category_idx;
            standard.log_thread_id = thread->thread_id_;
            standard.format_hash = format->format_hash;
            standard.log_format_str_type = format->format_type;
            standard.level = format->level;
            standard.padding = 0;
            standard.log_format_data_len = format->format_size;
            output = log_entry_handle(reinterpret_cast<const uint8_t*>(&standard), sizeof(standard));
            output.set_fast_layout(format, args, args_size);
            output.set_external_ext_head(reinterpret_cast<const _log_entry_ext_head_def*>(&thread->thread_name_len_));
            return true;
        }
    };
}
