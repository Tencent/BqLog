#pragma once
/*
 * Copyright (C) 2026 Tencent.
 * BQLOG is licensed under the Apache License, Version 2.0.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 */
#include "template/category_log_template_base.h"

namespace bq {
    class category_log_template_gdscript : public category_log_template_base {
    public:
        category_log_template_gdscript(const bq::string& class_name)
            : category_log_template_base(class_name)
        {
        }

    protected:
        virtual bq::string get_template_content() const override;
        virtual bq::string format(const bq::string& template_string, const category_node& root_node) const override;

    private:
        bq::string get_node_type_name(const category_node& node) const;
        bq::string get_category_names_code_recursive(const category_node& node) const;
        bq::string get_category_classes_code_recursive(const category_node& node, uint64_t& index, uint64_t& out_node_index) const;
        bq::string get_category_names_code(const category_node& root_node) const;
        bq::string get_category_classes_code(const category_node& root_node) const;
    };
}
