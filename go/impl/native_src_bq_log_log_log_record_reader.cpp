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
#include "native_src_bq_log_log_log_record_reader.h"

namespace bq {
    bool log_record_reader::make_recovery_error(log_buffer& buffer, const uint8_t* data,
        uint32_t size, bq::array<uint8_t, bq::aligned_allocator<uint8_t, 8>>& converted_data,
        log_entry_handle& output)
    {
        if (!buffer.is_current_reading_recovered()) {
            return false;
        }
        char message[192];
        uint64_t format_addr = 0;
        if (size >= sizeof(log_head_fast_def)) {
            format_addr = reinterpret_cast<const log_head_fast_def*>(data)->format_meta_addr;
        }
        const int32_t written = snprintf(message, sizeof(message),
            "[bqlog] fast log recovery failed: version=%" PRIu16 " format_addr=0x%" PRIx64,
            buffer.get_current_reading_version(), format_addr);
        if (written <= 0 || written >= static_cast<int32_t>(sizeof(message))) {
            return false;
        }
        static const char thread_name[] = "bqlog";
        const uint32_t format_size = static_cast<uint32_t>(written);
        const uint32_t ext_offset = static_cast<uint32_t>(sizeof(_log_entry_head_def)
            + bq::align_4(format_size));
        const uint32_t total_size = ext_offset + static_cast<uint32_t>(sizeof(_log_entry_ext_head_def) + sizeof(thread_name) - 1);
        converted_data.clear();
        converted_data.fill_uninitialized(total_size);
        uint8_t* target = &converted_data[0];
        memset(target, 0, total_size);
        auto& head = *reinterpret_cast<_log_entry_head_def*>(target);
        head.timestamp_epoch = size >= sizeof(uint64_t) ? buffer.get_fast_record_epoch_ms(*reinterpret_cast<const uint64_t*>(data)) : 0;
        head.ext_info_offset = ext_offset;
        head.log_format_str_type = static_cast<uint8_t>(log_arg_type_enum::string_utf8_type);
        head.level = static_cast<uint8_t>(log_level::warning);
        head.log_format_data_len = format_size;
        head.format_hash = bq::util::get_hash_64(message, format_size);
        memcpy(target + sizeof(head), message, format_size);
        target[ext_offset] = static_cast<uint8_t>(sizeof(thread_name) - 1);
        memcpy(target + ext_offset + sizeof(_log_entry_ext_head_def),
            thread_name, sizeof(thread_name) - 1);
        output = log_entry_handle(target, total_size);
        return true;
    }
}
