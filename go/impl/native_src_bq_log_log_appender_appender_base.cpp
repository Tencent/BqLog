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
#include "native_src_bq_log_log_appender_appender_base.h"
#include "native_src_bq_log_log_log_manager.h"

#include "native_src_bq_log_global_log_vars.h"
#include "native_src_bq_log_log_log_imp.h"
#include "native_src_bq_log_utils_log_utils.h"

namespace bq {
    appender_base::appender_base()
    {
        clear();
    }

    appender_base::~appender_base()
    {
        clear();
    }

    bq::string appender_base::get_config_name_by_type(const appender_base::appender_type type)
    {
        return log_global_vars::get().log_appender_type_names_[static_cast<int32_t>(type)];
    }

    void appender_base::set_enable(bool enable)
    {
        enabled_.store_relaxed(enable);
    }

    bool appender_base::get_enable()
    {
        return enabled_.load_relaxed();
    }

    void appender_base::clear()
    {
        time_zone_.reset();
        log_level_bitmap_.clear();
        parent_log_ = nullptr;
        layout_ptr_ = nullptr;
        name_.clear();
        categories_mask_array_.clear();
        categories_mask_config_.clear();
    }

    bool appender_base::init(const bq::string& name, const bq::property_value& config_obj, const log_imp* parent_log)
    {
        clear();
        parent_log_ = parent_log;
        name_ = name;
        if (!set_basic_configs(config_obj)) {
            clear();
            return false;
        }
        return init_impl(config_obj);
    }

    bool appender_base::reset(const bq::property_value& config_obj)
    {
        bq::string type_str = config_obj["type"].is_string() ? (bq::string)(config_obj["type"]) : "";
        if (!get_config_name_by_type(type_).equals_ignore_case(type_str)) {
            return false;
        }
        auto parent_log_backup = parent_log_;
        auto name_backup = name_;
        clear();
        parent_log_ = parent_log_backup;
        name_ = name_backup;
        if (!set_basic_configs(config_obj)) {
            return false;
        }
        return reset_impl(config_obj);
    }

    bool appender_base::is_valid_file_name(const bq::property_value& config_obj)
    {
        const auto& file_name_obj = config_obj["file_name"];
        // the loader drops an empty value, but a value of blanks survives the parse
        return file_name_obj.is_string() && !((bq::string)file_name_obj).trim().is_empty();
    }

    appender_base::config_check_result appender_base::check_config(const bq::property_value& config_obj)
    {
        const auto& type_obj = config_obj["type"];
        if (!type_obj.is_string()) {
            return config_check_result::ignore;
        }
        const bq::string type_str = ((bq::string)type_obj).trim();
        for (int32_t i = 0; i < (int32_t)appender_type::type_count; ++i) {
            if (!type_str.equals_ignore_case(get_config_name_by_type((appender_type)i))) {
                continue;
            }
            const appender_type type = static_cast<appender_type>(i);
            if ((type == appender_type::text_file || type == appender_type::compressed_file) && !is_valid_file_name(config_obj)) {
                return config_check_result::reject;
            }
            return config_check_result::ok;
        }
        // raw_file was removed, and an appender from another version may be named anything
        return config_check_result::ignore;
    }

    bool appender_base::log_recovery_error(const log_entry_handle& handle)
    {
        return log_if_enabled(handle);
    }

    bool appender_base::set_basic_configs(const bq::property_value& config_obj)
    {
        const auto& levels_array = config_obj["levels"];
        if (!bq::log_utils::get_log_level_bitmap_by_config(levels_array, log_level_bitmap_)) {
            util::log_device_console(bq::log_level::info, "bq log info: no levels config was found in appender type %s, use default level \"all\"", ((string)config_obj["type"]).c_str());
            log_level_bitmap_.add_level("all");
        }

        if (config_obj["time_zone"].is_string()) {
            bq::string time_zone_str = ((string)config_obj["time_zone"]).trim();
            time_zone_.parse_by_string(time_zone_str);
        }

        if (config_obj["enable"].is_bool()) {
            enabled_.store_relaxed(static_cast<bool>(config_obj["enable"]));
        }

        // config verification is already done in log_imp::add_appender
        bq::string type_str = ((string)config_obj["type"]).trim();
        for (int32_t i = 0; i < (int32_t)appender_base::appender_type::type_count; ++i) {
            if (type_str.equals_ignore_case(appender_base::get_config_name_by_type((appender_base::appender_type)i))) {
                type_ = (appender_base::appender_type)i;
                break;
            }
        }

        // init categories mask
        {
            categories_mask_config_.clear();
            const auto& categories_mask_config = config_obj["categories_mask"];
            if (categories_mask_config.is_array()) {
                for (typename property_value::array_type::size_type i = 0; i < categories_mask_config.array_size(); ++i) {
                    if (categories_mask_config[i].is_string()) {
                        bq::string mask = (string)categories_mask_config[i];
                        categories_mask_config_.push_back(bq::move(mask));
                    }
                }
            }
        }

        categories_mask_array_.clear();
        auto& categories_name_array_ = parent_log_->get_categories_name();
        for (size_t i = 0; i < categories_name_array_.size(); ++i) {
            const auto& category_name = categories_name_array_[i];
            uint8_t mask = 0;
            if (categories_mask_config_.size() == 0) {
                mask = 1;
            } else {
                for (const bq::string& mask_config : categories_mask_config_) {
                    if (mask_config == "*" || category_name.begin_with(mask_config)) {
                        mask = 1;
                        break;
                    }
                }
            }
            categories_mask_array_.push_back(mask);
        }
        if (parent_log_->get_thread_mode() == log_thread_mode::async) {
            layout_ptr_ = &log_manager::instance().get_public_layout();
        } else {
            layout_ptr_ = const_cast<layout*>(&(parent_log_->get_layout()));
        }
        return true;
    }
}
