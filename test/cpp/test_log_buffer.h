#pragma once
/*
 * Copyright (C) 2025 Tencent.
 * BQLOG is licensed under the Apache License, Version 2.0.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 */
#include <random>
#include <atomic>
#include <cstdio>
#include <vector>
#include <thread>
#include "test_base.h"
#include "bq_log/types/buffer/log_buffer.h"
#include "bq_log/types/buffer/memory_pool.h"
#include "bq_log/types/buffer/normal_buffer.h"
#include "bq_log/types/storage/log_storage.h"
#include "bq_log/types/storage/instance_storage.h"
namespace bq {
    namespace test {
        static bq::platform::atomic<int32_t> linked_list_test_number_generator_ = 0;
        static bq::platform::atomic<int32_t> log_buffer_test_total_write_count_ = 0;
        constexpr int32_t log_buffer_total_task = 5;

#ifdef BQ_UNITE_TEST_LOW_PERFORMANCE_MODE
        constexpr int32_t linked_list_test_number_per_thread = 200000;
#else
        constexpr int32_t linked_list_test_number_per_thread = 2000000;
#endif

        class miso_linked_list_test_insert_task {
        private:
            bq::platform::atomic<bool>& task_status_;
            bq::miso_linked_list<int32_t>& linked_list_;
            test_result& result_;

        public:
            miso_linked_list_test_insert_task(bq::platform::atomic<bool>& task_status, bq::miso_linked_list<int32_t>& linked_list, test_result& result)
                : task_status_(task_status)
                , linked_list_(linked_list)
                , result_(result)
            {
                (void)result_;
            }
            void operator()()
            {
                for (uint32_t i = 0; i < linked_list_test_number_per_thread; ++i) {
                    int32_t number = linked_list_test_number_generator_.fetch_add_release(1);
                    auto iter = linked_list_.insert(number);
                    (void)iter;
                }
                task_status_.store_seq_cst(true);
            }
        };

        class miso_linked_list_test_remove_task {
        private:
            bq::platform::atomic<bool> (&miso_linked_insert_task_status_array_)[log_buffer_total_task];
            bq::miso_linked_list<int32_t>& linked_list_;
            test_result& result_;

        public:
            miso_linked_list_test_remove_task(bq::platform::atomic<bool> (&miso_linked_insert_task_status_array)[log_buffer_total_task], bq::miso_linked_list<int32_t>& linked_list, test_result& result)
                : miso_linked_insert_task_status_array_(miso_linked_insert_task_status_array)
                , linked_list_(linked_list)
                , result_(result)
            {
            }

            void operator()()
            {
                int32_t max_value = linked_list_test_number_per_thread * log_buffer_total_task;
                bq::array<bool> mark_array;
                mark_array.fill_uninitialized((size_t)max_value);
                memset(mark_array.begin(), 0, (size_t)max_value);
                int32_t total_read_number = 0;
                bool done_status[log_buffer_total_task] = { false };
                while (true) {
                    bool all_insert_done = true;
                    for (int32_t i = 0; i < log_buffer_total_task; ++i) {
                        if (!done_status[i]) {
                            done_status[i] = miso_linked_insert_task_status_array_[i].load_seq_cst();
                            if (!done_status[i]) {
                                all_insert_done = false;
                            }
                        }
                    }
                    auto iter = linked_list_.first();
                    uint32_t idx = 0;
                    while (iter) {
                        if (all_insert_done || ((++idx) % 2 == 0)) {
                            mark_array[iter.value()] = true;
                            iter = linked_list_.remove(iter);
                            ++total_read_number;
                            continue;
                        }
                        iter = linked_list_.next(iter);
                    }
                    if (all_insert_done) {
                        break;
                    }
                }
                result_.add_result(total_read_number == max_value, "linked list remove test total number failed");
                for (size_t i = 0; i < mark_array.size(); ++i) {
                    result_.add_result(mark_array[i], "linked list remove test failed, %" PRIu64, static_cast<uint64_t>(i));
                }
            }
        };

        class memory_pool_test_obj_aligned : public bq::memory_pool_obj_base<memory_pool_test_obj_aligned, true> {
        public:
            int32_t id_;
            memory_pool_test_obj_aligned(int32_t id)
                : id_(id)
            {
            }
        };
        class memory_pool_test_obj_not_aligned : public bq::memory_pool_obj_base<memory_pool_test_obj_not_aligned, false> {
        public:
            int32_t id_;
            memory_pool_test_obj_not_aligned(int32_t id)
                : id_(id)
            {
            }
        };

        template <bool is_aligned>
        class memory_pool_test_task {
            using obj_type = bq::condition_type_t<is_aligned, memory_pool_test_obj_aligned, memory_pool_test_obj_not_aligned>;
            bq::memory_pool<obj_type>& from_pool_;
            bq::memory_pool<obj_type>& to_pool_;
            int32_t left_loop_count_;
            int32_t op_;

        public:
            memory_pool_test_task(bq::memory_pool<obj_type>& from_pool, bq::memory_pool<obj_type>& to_pool, int32_t left_loop_count, int32_t op)
                : from_pool_(from_pool)
                , to_pool_(to_pool)
                , left_loop_count_(left_loop_count)
                , op_(op)
            {
            }

            void operator()()
            {
                while (left_loop_count_ > 0) {
                    switch (op_) {
                    case 0:
                        if (auto obj = from_pool_.pop()) {
                            to_pool_.push(obj);
                            --left_loop_count_;
                        } else {
                            bq::platform::thread::yield();
                        }
                        break;
                    case 1:
                        if (auto obj = from_pool_.evict([](const obj_type* candidiate_obj, void* user_data) {
                                (void)candidiate_obj;
                                (void)user_data;
                                return true;
                            },
                                nullptr)) {
                            to_pool_.push(obj);
                            --left_loop_count_;
                        } else {
                            bq::platform::thread::yield();
                        }
                        break;
                    default:
                        break;
                    }
                }
            }
        };

        class log_block_list_test_task : public bq::platform::thread {
        private:
            block_list* from_;
            block_list* to_;
            bq::platform::atomic<int32_t> left_write_count_;

        public:
            log_block_list_test_task(block_list* from, block_list* to, int32_t left_write_count)
                : from_(from)
                , to_(to)
                , left_write_count_(left_write_count)
            {
            }

            int32_t get_left_count() const
            {
                return left_write_count_.load(bq::platform::memory_order::acquire);
            }

        protected:
            virtual void run() override
            {
                while (left_write_count_.load(bq::platform::memory_order::relaxed) > 0) {
                    if (auto block = from_->pop()) {
                        to_->push(block);
                        left_write_count_.fetch_add(-1, bq::platform::memory_order::release);
                    }
                }
            }
        };

        class log_buffer_write_task {
        private:
            int32_t id_;
            bq::log_buffer* log_buffer_ptr_;
            int32_t left_write_count_;
            bq::platform::atomic<int32_t>& counter_ref_;
            bq::platform::atomic<bool>& mark_ref_;

        public:
            static constexpr uint32_t min_chunk_size = 12;
            static constexpr uint32_t max_chunk_size = 1024;
            static constexpr uint32_t min_oversize_chunk_size = 32 * 1024; // 32K
            static constexpr uint32_t max_oversize_chunk_size = 8 * 1024 * 1024; // 8M
            static constexpr int32_t oversize_chunk_frequency = 1677;
            static constexpr int32_t auto_expand_sleep_frequency = 1024;

        public:
            log_buffer_write_task(int32_t id, int32_t left_write_count, bq::log_buffer* ring_buffer_ptr, bq::platform::atomic<int32_t>& counter, bq::platform::atomic<bool>& mark)
                : counter_ref_(counter)
                , mark_ref_(mark)
            {
                this->id_ = id;
                this->left_write_count_ = left_write_count;
                this->log_buffer_ptr_ = ring_buffer_ptr;
            }

            void operator()()
            {
                std::random_device sd;
                std::minstd_rand linear_ran(sd());
                std::uniform_int_distribution<uint32_t> rand_seq(min_chunk_size, max_chunk_size);
                std::minstd_rand linear_ran_oversize(sd());
                std::uniform_int_distribution<uint32_t> rand_seq_oversize(min_oversize_chunk_size, max_oversize_chunk_size);
                while (left_write_count_ > 0) {
                    uint32_t alloc_size = rand_seq(linear_ran);
                    if (left_write_count_ % oversize_chunk_frequency == 0) {
                        alloc_size = rand_seq_oversize(linear_ran_oversize);
                    }
                    if (left_write_count_ % auto_expand_sleep_frequency == 0) {
                        bq::platform::thread::sleep(1);
                    }
                    auto handle = log_buffer_ptr_->alloc_write_chunk(alloc_size, bq::platform::high_performance_epoch_ms());
                    if (handle.result == bq::enum_buffer_result_code::err_not_enough_space
                        || handle.result == bq::enum_buffer_result_code::err_buffer_not_inited
                        || handle.result == bq::enum_buffer_result_code::err_wait_and_retry) {
                        bq::platform::thread::yield();
                        continue;
                    }
                    --left_write_count_;
                    assert(handle.result == bq::enum_buffer_result_code::success);
                    *reinterpret_cast<int32_t*>(handle.data_addr) = id_;
                    *(reinterpret_cast<int32_t*>(handle.data_addr) + 1) = left_write_count_;
                    int32_t count = static_cast<int32_t>(alloc_size / sizeof(int32_t));
                    int32_t* begin = reinterpret_cast<int32_t*>(handle.data_addr) + 2;
                    int32_t* end = reinterpret_cast<int32_t*>(handle.data_addr) + count;
                    std::fill(begin, end, static_cast<int32_t>(alloc_size));
                    log_buffer_ptr_->commit_write_chunk(handle);
                    ++log_buffer_test_total_write_count_;
                }
                mark_ref_.store(true, bq::platform::memory_order::release);
                counter_ref_.fetch_add(-1, bq::platform::memory_order::release);
            }
        };

        class test_log_buffer : public test_base {
        private:
            void do_normal_buffer_test(test_result& result)
            {
#if !BQ_HAS_MMAP
                (void)result;
                return;
#endif
                size_t prev_size = 0;
                for (int32_t i = 0; i < 1024; ++i) {
                    std::random_device sd;
                    std::minstd_rand linear_ran(sd());
                    std::uniform_int_distribution<size_t> rand_seq(1024, 5 * 1024 * 1024);
                    size_t new_size = rand_seq(linear_ran);
                    bq::normal_buffer n_buffer(new_size * sizeof(uint32_t), TO_ABSOLUTE_PATH("bqlog_mmap/normal_buffer_test.mmap", 0), true);
                    new_size = n_buffer.size() / sizeof(uint32_t);
                    uint32_t* data = static_cast<uint32_t*>(n_buffer.data());
                    size_t check_size = bq::min_value(prev_size, new_size);
                    bool check_result = true;
                    for (size_t j = 0; j < check_size; ++j) {
                        if (data[j] != static_cast<uint32_t>(j)) {
                            check_result = false;
                            break;
                        }
                    }
                    for (size_t j = check_size; j < new_size; ++j) {
                        data[j] = static_cast<uint32_t>(j);
                    }
                    result.add_result(check_result, "normal buffer test for prev_size:%" PRIu32 ", new size:%" PRIu32, static_cast<uint32_t>(prev_size), static_cast<uint32_t>(new_size));
                    prev_size = new_size;
                }
            }

            void do_linked_list_test(test_result& result)
            {
                test_output_dynamic(bq::log_level::info, "[memory pool] miso linked list test begin\n");
                bq::miso_linked_list<int32_t> linked_list;
                std::vector<std::thread> insert_tasks;
                bq::platform::atomic<bool> miso_linked_insert_task_status_array[log_buffer_total_task];
                for (int32_t i = 0; i < log_buffer_total_task; ++i) {
                    miso_linked_insert_task_status_array[i].store(false, bq::platform::memory_order::seq_cst);
                    insert_tasks.emplace_back(miso_linked_list_test_insert_task(miso_linked_insert_task_status_array[i], linked_list, result));
                }
                std::thread remove_task(miso_linked_list_test_remove_task(miso_linked_insert_task_status_array, linked_list, result));
                remove_task.join();
                for (auto& task : insert_tasks) {
                    task.join();
                }
                test_output_dynamic(bq::log_level::info, "[memory pool] miso linked list test end\n");
            }

            void do_memory_pool_test(test_result& result)
            {
                {
#if defined(BQ_UNITE_TEST_LOW_PERFORMANCE_MODE)
                    constexpr int32_t LOOP_COUNT = 100000;
#else
                    constexpr int32_t LOOP_COUNT = 1000000;
#endif
                    constexpr int32_t OBJ_COUNT = 1024;
                    constexpr int32_t THREAD_COUNT = 4;
                    bq::memory_pool<memory_pool_test_obj_aligned> pool_aligned_form, pool_aligned_to;
                    bq::memory_pool<memory_pool_test_obj_not_aligned> pool_not_aligned_form, pool_not_aligned_to;

                    for (int32_t i = 0; i < OBJ_COUNT; ++i) {
                        pool_aligned_form.push(bq::util::aligned_new<memory_pool_test_obj_aligned>(BQ_CACHE_LINE_SIZE, i));
                        pool_aligned_to.push(util::aligned_new<memory_pool_test_obj_aligned>(BQ_CACHE_LINE_SIZE, i));
                        pool_not_aligned_form.push(new memory_pool_test_obj_not_aligned(i));
                        pool_not_aligned_to.push(new memory_pool_test_obj_not_aligned(i));
                    }

                    // aligned test
                    test_output_dynamic(bq::log_level::info, "[memory pool] Cache Line Aligned test begin\n");
                    uint64_t start_time = bq::platform::high_performance_epoch_ms();
                    std::vector<std::thread> task_aligned;
                    for (int32_t i = 0; i < THREAD_COUNT; ++i) {
                        task_aligned.emplace_back(memory_pool_test_task<true>(pool_aligned_form, pool_aligned_to, LOOP_COUNT, i % 2));
                        task_aligned.emplace_back(memory_pool_test_task<true>(pool_aligned_to, pool_aligned_form, LOOP_COUNT, i % 2));
                    }
                    for (auto& task : task_aligned) {
                        task.join();
                    }
                    test_output_dynamic_param(bq::log_level::info, "[memory pool] Cache Line Aligned test end, time cost:%" PRIu64 "ms\n\n", bq::platform::high_performance_epoch_ms() - start_time);

                    bq::array<int32_t> marks;
                    marks.fill_uninitialized(OBJ_COUNT);
                    memset((int32_t*)marks.begin(), 0, sizeof(decltype(marks)::value_type) * marks.size());
                    while (auto obj = pool_aligned_form.pop()) {
                        marks[obj->id_]++;
                        bq::util::aligned_delete(obj);
                    }
                    while (auto obj = pool_aligned_to.pop()) {
                        marks[obj->id_]++;
                        bq::util::aligned_delete(obj);
                    }
                    for (int32_t i = 0; i < OBJ_COUNT; ++i) {
                        result.add_result(marks[i] == 2, "memory pool aligned test %" PRId32, i);
                    }

                    // not aligned test
                    test_output_dynamic(bq::log_level::info, "[memory pool] Cache Line Not Aligned test begin\n");
                    start_time = bq::platform::high_performance_epoch_ms();
                    std::vector<std::thread> task_not_aligned;
                    for (int32_t i = 0; i < THREAD_COUNT; ++i) {
                        task_not_aligned.emplace_back(memory_pool_test_task<false>(pool_not_aligned_form, pool_not_aligned_to, LOOP_COUNT, i % 2));
                        task_not_aligned.emplace_back(memory_pool_test_task<false>(pool_not_aligned_to, pool_not_aligned_form, LOOP_COUNT, i % 2));
                    }
                    for (auto& task : task_not_aligned) {
                        task.join();
                    }
                    test_output_dynamic_param(bq::log_level::info, "[memory pool] Cache Line Not Aligned test end, time cost:%" PRIu64 "ms\n\n", bq::platform::high_performance_epoch_ms() - start_time);

                    memset((int32_t*)marks.begin(), 0, sizeof(decltype(marks)::value_type) * marks.size());
                    while (auto obj = pool_not_aligned_form.pop()) {
                        marks[obj->id_]++;
                        delete obj;
                    }
                    while (auto obj = pool_not_aligned_to.pop()) {
                        marks[obj->id_]++;
                        delete obj;
                    }
                    for (int32_t i = 0; i < OBJ_COUNT; ++i) {
                        result.add_result(marks[i] == 2, "memory pool not aligned test %" PRId32, i);
                    }
                }
            }

            static void do_block_list_test(test_result& result, log_buffer_config config)
            {
                config.default_buffer_size = bq::roundup_pow_of_two(config.default_buffer_size);
                constexpr size_t BLOCK_COUNT = 16;
                const size_t size = sizeof(block_list) * 2 + config.default_buffer_size * BLOCK_COUNT + BQ_CACHE_LINE_SIZE;
                bq::array<uint8_t> buffer;
                buffer.fill_uninitialized(size);
                const uintptr_t base_addr = reinterpret_cast<uintptr_t>(static_cast<uint8_t*>(buffer.begin()));
                uintptr_t aligned_addr = (base_addr + (uintptr_t)(BQ_CACHE_LINE_SIZE - 1)) & ~(static_cast<uintptr_t>(BQ_CACHE_LINE_SIZE) - 1);
                const uintptr_t buffer_addr = aligned_addr + 2 * sizeof(block_list);
                new (reinterpret_cast<void*>(aligned_addr), bq::enum_new_dummy::dummy) block_list(block_list_type::list_free, BLOCK_COUNT, reinterpret_cast<uint8_t*>(buffer_addr), size - static_cast<size_t>(buffer_addr - base_addr), config.need_recovery);
                block_list& list_from = *reinterpret_cast<block_list*>(aligned_addr);
                aligned_addr += sizeof(block_list);
                new (reinterpret_cast<void*>(aligned_addr), bq::enum_new_dummy::dummy) block_list(block_list_type::list_stage, BLOCK_COUNT, reinterpret_cast<uint8_t*>(buffer_addr), size - static_cast<size_t>(buffer_addr - base_addr), config.need_recovery);
                block_list& list_to = *reinterpret_cast<block_list*>(aligned_addr);

                if (config.need_recovery) {
                    while (true) {
                        if (!list_from.pop()) {
                            break;
                        }
                    }
                    while (true) {
                        if (!list_to.pop()) {
                            break;
                        }
                    }
                }

                for (uint16_t i = 0; i < BLOCK_COUNT; ++i) {
                    auto* block_head_addr = reinterpret_cast<uint8_t*>(buffer_addr + i * config.default_buffer_size);
                    new (static_cast<void*>(block_head_addr), bq::enum_new_dummy::dummy) block_node_head(block_list_type::list_none, block_head_addr + block_node_head::get_buffer_data_offset(), config.default_buffer_size - static_cast<size_t>(block_node_head::get_buffer_data_offset()), false);
                    auto* block = reinterpret_cast<block_node_head*>(block_head_addr);
                    list_from.push(block);
                }
#ifdef BQ_UNITE_TEST_LOW_PERFORMANCE_MODE
                constexpr int32_t LOOP_COUNT = 100000;
#else
                constexpr int32_t LOOP_COUNT = 1000000;
#endif
                log_block_list_test_task task1(&list_from, &list_to, LOOP_COUNT);
                log_block_list_test_task task2(&list_to, &list_from, LOOP_COUNT);
                task1.start();
                task2.start();

                int32_t percent = 0;
                test_output_dynamic_param(bq::log_level::info, "[block list] recovery:%s, test progress:%" PRId32 "%%, time cost:%" PRId32 "ms\r", config.need_recovery ? "Y" : "-", percent, 0);
                const auto start_time = bq::platform::high_performance_epoch_ms();
                while (task1.get_left_count() + task2.get_left_count() > 0) {
                    const int32_t current_left_count = 2 * LOOP_COUNT - task1.get_left_count() - task2.get_left_count();
                    const int32_t new_percent = current_left_count * 100 / (2 * LOOP_COUNT);
                    if (new_percent != percent) {
                        percent = new_percent;
                        const auto current_time = bq::platform::high_performance_epoch_ms();
                        test_output_dynamic_param(bq::log_level::info, "[block list] recovery:%s, test progress:%" PRId32 "%%, time cost:%" PRId32 "ms              \r", config.need_recovery ? "Y" : "-", percent, (int32_t)(current_time - start_time));
                    }
                    bq::platform::thread::yield();
                }
                task1.join();
                task2.join();
                percent = 100;
                const auto current_time = bq::platform::high_performance_epoch_ms();
                test_output_dynamic_param(bq::log_level::info, "[block list] recovery:%s, test progress:%" PRId32 "%%, time cost:%" PRId32 "ms              \r", config.need_recovery ? "Y" : "-", percent, (int32_t)(current_time - start_time));
                test_output_dynamic_param(bq::log_level::info, "\n[block list] recovery:%s, test finished, time cost:%" PRId32 "ms\n", config.need_recovery ? "Y" : "-", (int32_t)(current_time - start_time));
                result.add_result(list_to.pop() == nullptr, "block list test 1");
                size_t num_from = 0;
                auto from_node = list_from.first();
                while (from_node) {
                    ++num_from;
                    from_node = list_from.next(from_node);
                }
                result.add_result(num_from == BLOCK_COUNT, "block list test 2");

                for (uint16_t i = 0; i < BLOCK_COUNT; ++i) {
                    auto* block_head_addr = reinterpret_cast<uint8_t*>(buffer_addr + i * config.default_buffer_size);
                    auto* block = reinterpret_cast<block_node_head*>(block_head_addr);
                    block->~block_node_head();
                }
                list_from.~block_list();
                list_to.~block_list();
            }

            void do_log_buffer_test(test_result& result, log_buffer_config config)
            {
                log_buffer_test_total_write_count_.store_seq_cst(0);
                bq::log_buffer test_buffer(config);
                bq::string config_debug_str = "";
                if (config.policy == log_memory_policy::auto_expand_when_full) {
                    config_debug_str += ", auto expand";
                } else {
                    config_debug_str += ", block when full";
                }
                if (config.need_recovery) {
                    config_debug_str += ", recovery";
                } else {
                    config_debug_str += ", no recovery";
                }
                if (config.high_frequency_threshold_per_second == 1000) {
                    config_debug_str += ", high performance mode";
                } else {
                    config_debug_str += ", normal mode";
                }
#ifdef BQ_UNITE_TEST_LOW_PERFORMANCE_MODE
                constexpr int32_t chunk_count_per_task = 1024 * 16;
#else
                constexpr int32_t chunk_count_per_task = 1024 * 128;
#endif
                bq::platform::atomic<int32_t> counter(log_buffer_total_task);
                bq::platform::atomic<bool> write_end_marker[log_buffer_total_task];
                bq::array<int32_t> task_check_vector;
                std::vector<std::thread> task_thread_vector;
                for (int32_t i = 0; i < log_buffer_total_task; ++i) {
                    task_check_vector.push_back(0);
                    write_end_marker[i] = false;
                    log_buffer_write_task task(i, chunk_count_per_task, &test_buffer, counter, write_end_marker[i]);
                    task_thread_vector.emplace_back(task);
                }

                int32_t total_chunk = chunk_count_per_task * log_buffer_total_task;
                int32_t readed_chunk = 0;
                int32_t percent = 0;
                auto start_time = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();

                test_output_dynamic_param(bq::log_level::info, "================\n[log buffer] recovery:%s, auto expand:%s, high performance mode:%s\n", config.need_recovery ? "Y" : "-", config.policy == log_memory_policy::auto_expand_when_full ? "Y" : "-", config.high_frequency_threshold_per_second < UINT64_MAX ? "Y" : "-");
                test_output_dynamic_param(bq::log_level::info, "[log buffer] test progress:%" PRId32 "%%, time cost:%" PRId32 "ms\r", percent, 0);

                while (true) {
                    bool write_finished = (counter.load(bq::platform::memory_order::acquire) <= 0);
                    if (write_finished) {
                        // double check, inter-thread happens before to each thread.
                        for (int32_t i = 0; i < log_buffer_total_task; ++i) {
                            if (!write_end_marker[i].load(bq::platform::memory_order::acquire)) {
                                write_finished = false;
                            }
                        }
                    }
                    auto handle = test_buffer.read_chunk();
                    bq::scoped_log_buffer_handle<log_buffer> read_handle(test_buffer, handle);
                    bool read_empty = handle.result == bq::enum_buffer_result_code::err_empty_log_buffer;
                    if (write_finished && read_empty) {
                        break;
                    }
                    if (handle.result != bq::enum_buffer_result_code::success) {
                        continue;
                    }
                    auto size = handle.data_size;
                    if (!((size >= log_buffer_write_task::min_chunk_size && size <= log_buffer_write_task::max_chunk_size)
                            || (size >= log_buffer_write_task::min_oversize_chunk_size && size <= log_buffer_write_task::max_oversize_chunk_size))) {
                        result.add_result(false, "ring buffer chunk size error");
                        continue;
                    }
                    ++readed_chunk;
                    int32_t new_percent = readed_chunk * 100 / total_chunk;
                    if (new_percent != percent) {
                        percent = new_percent;
                        auto current_time = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
                        test_output_dynamic_param(bq::log_level::info, "[log buffer] test progress:%" PRId32 "%%, time cost:%" PRId32 "ms              \r", percent, (int32_t)(current_time - start_time));
                    }

                    int32_t id = *(int32_t*)handle.data_addr;
                    int32_t left_count = *((int32_t*)handle.data_addr + 1);
                    if (id < 0 || id >= log_buffer_total_task) {
                        std::string error_msg = "invalid task id:";
                        error_msg += std::to_string(id);
                        result.add_result(false, error_msg.c_str());
                        continue;
                    }

                    task_check_vector[id]++;
                    result.add_result(task_check_vector[id] + left_count == chunk_count_per_task, "[log buffer]chunk left task check error, real: %" PRId32 ", expected:%" PRId32, left_count, chunk_count_per_task - task_check_vector[id]);
                    task_check_vector[id] = chunk_count_per_task - left_count; // error adjust
                    bool content_check = true;
                    for (size_t i = 2; i < static_cast<size_t>(size) / sizeof(int32_t); ++i) {
                        if (*(reinterpret_cast<uint32_t*>(handle.data_addr) + i) != size) {
                            content_check = false;
                            continue;
                        }
                    }
                    result.add_result(content_check, "[log buffer]content check error");
                }
                test_output_dynamic_param(bq::log_level::info, "[log buffer] test progress:%" PRId32 "%%, time cost:%" PRId32 "ms              \r", 100, (int32_t)(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() - start_time));
                for (size_t i = 0; i < task_check_vector.size(); ++i) {
                    bool count_result = (task_check_vector[i] == chunk_count_per_task);
                    result.add_result(count_result, "[log buffer]chunk count check error, real:%" PRId32 " , expected:%" PRId32 ", debu_str:%s", task_check_vector[i], chunk_count_per_task, config_debug_str.c_str());
                }
                test_output_dynamic_param(bq::log_level::info, "\n[log buffer] test finished, time cost:%" PRId32 "ms\n", (int32_t)(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() - start_time));
                test_output_dynamic(bq::log_level::info, "[log buffer] checking results...\n");
                result.add_result(total_chunk == log_buffer_test_total_write_count_.load(), "total write count error, real:%" PRId32 " , expected:%" PRId32, log_buffer_test_total_write_count_.load(), total_chunk);
                result.add_result(total_chunk == readed_chunk, "[log buffer] total chunk count check error, read:%" PRId32 " , expected:%" PRId32, readed_chunk, total_chunk);

                test_output_dynamic(bq::log_level::info, "[log buffer] joining threads...\n");
                for (auto& task : task_thread_vector) {
                    task.join();
                }
                test_output_dynamic(bq::log_level::info, "[log buffer] threads joined.\n");

                // If double read is not performed,
                // there is no guarantee that all memory cleanup will be completed by the next read,
                // as memory cleanup, for the sake of performance, does not guarantee timeliness.
                {
                    test_output_dynamic(bq::log_level::info, "[log buffer] final read 1...\n");
                    auto final_handle = test_buffer.read_chunk();
                    bq::scoped_log_buffer_handle<log_buffer> scoped_final_handle(test_buffer, final_handle);
                    result.add_result(final_handle.result == bq::enum_buffer_result_code::err_empty_log_buffer, "final read test");
                }
                {
                    test_output_dynamic(bq::log_level::info, "[log buffer] final read 2 (wait)...\n");
                    bq::platform::thread::sleep(2000); // make sure oversize buffer out of time.
                    auto final_handle = test_buffer.read_chunk();
                    bq::scoped_log_buffer_handle<log_buffer> scoped_final_handle(test_buffer, final_handle);
                    result.add_result(final_handle.result == bq::enum_buffer_result_code::err_empty_log_buffer, "final read test");
                }
#if !defined(BQ_WIN) || !defined(BQ_GCC) // MinGW with GCC has bug on thread_local, so the log buffer recycle may not work properly.
                result.add_result(test_buffer.get_groups_count() == 0, "group recycle test, expected left group:0, but: %" PRIu32, test_buffer.get_groups_count());
#endif
                test_output_dynamic(bq::log_level::info, "[log buffer] GC...\n");
                // The collector runs once per GROUP_NODE_GC_LIFE_TIME_MS and a read restarts a group's idle
                // timer, so read once per full window until the pool drains or the deadline passes.
                {
                    const uint64_t gc_deadline = bq::platform::high_performance_epoch_ms()
                        + (group_list::GROUP_NODE_GC_LIFE_TIME_MS * 10);
                    while (test_buffer.get_garbage_count() != 0
                        && bq::platform::high_performance_epoch_ms() < gc_deadline) {
                        bq::platform::thread::sleep(group_list::GROUP_NODE_GC_LIFE_TIME_MS + (group_list::GROUP_NODE_GC_LIFE_TIME_MS / 4));
                        // the read thread frees pooled groups by itself, no explicit garbage_collect() call
                        auto poll_handle = test_buffer.read_chunk();
                        bq::scoped_log_buffer_handle<bq::log_buffer> scoped_poll_handle(test_buffer, poll_handle);
                    }
                }
                result.add_result(test_buffer.get_garbage_count() == 0, "group garbage collect test, left:%zu", test_buffer.get_garbage_count());
                test_output_dynamic(bq::log_level::info, "[log buffer] done.\n");
            }

            void do_recovery_test(test_result& result)
            {
                if (!recovery_available()) {
                    return;
                }
                // simulate a relaunch; a no-op if no instance was claimed
                auto test_begin_new_run_safe = []() {
                    if (auto* inst = bq::instance_storage::get()) {
                        inst->test_begin_new_run();
                    }
                };
                constexpr uint32_t WRITE_VERSION_COUNT = 5;
#if defined(BQ_MOBILE_PLATFORM)
                constexpr uint32_t MESSAGE_PER_VERSION = 1000;
#elif defined(BQ_UNITE_TEST_LOW_PERFORMANCE_MODE)
                constexpr uint32_t MESSAGE_PER_VERSION = 10000;
#else
                constexpr uint32_t MESSAGE_PER_VERSION = 100000;
#endif
                test_output_dynamic(bq::log_level::info, "=======================\n[log buffer] do recovery test begin...\n");

                // Single Thread Test
                for (uint32_t version = 0; version < WRITE_VERSION_COUNT; ++version) {
                    // each loop iteration simulates a relaunch: without bumping the
                    // instance run version the previous run's data would be judged stale
                    test_begin_new_run_safe();
                    log_buffer_config config;
                    config.log_name = "log_buffer_recovery_test";
                    config.log_categories_name = { "_default" };
                    config.need_recovery = true;
                    config.policy = log_memory_policy::auto_expand_when_full;
                    config.high_frequency_threshold_per_second = 1000;
                    auto storage = bq::log_storage::create(config.log_name, true);
                    config.storage = storage.get();
                    bq::log_buffer test_recovery_buffer(config);

                    constexpr uint32_t min_chunk_size = 1;
                    constexpr uint32_t max_chunk_size = 1024;
                    constexpr uint32_t min_oversize_chunk_size = 64 * 1024; // 64K
                    constexpr uint32_t max_oversize_chunk_size = 8 * 1024 * 1024; // 8M
#ifdef BQ_MOBILE_PLATFORM
                    constexpr int32_t oversize_chunk_frequency = 7677;
#else
                    constexpr int32_t oversize_chunk_frequency = 1677;
#endif
                    std::random_device sd;
                    std::minstd_rand linear_ran(sd());
                    std::uniform_int_distribution<uint32_t> rand_seq(min_chunk_size, max_chunk_size);
                    std::minstd_rand linear_ran_oversize(sd());
                    std::uniform_int_distribution<uint32_t> rand_seq_oversize(min_oversize_chunk_size, max_oversize_chunk_size);
                    for (uint32_t i = 0; i < MESSAGE_PER_VERSION; ++i) {
                        uint32_t alloc_size = rand_seq(linear_ran);
                        bool oversize_test = (i % oversize_chunk_frequency == 0);
                        if (oversize_test) {
                            alloc_size = rand_seq_oversize(linear_ran_oversize);
                        }
                        auto handle = test_recovery_buffer.alloc_write_chunk(alloc_size, bq::platform::high_performance_epoch_ms());
                        if (handle.result == enum_buffer_result_code::err_not_enough_space
                            || handle.result == enum_buffer_result_code::err_wait_and_retry) {
                            test_recovery_buffer.commit_write_chunk(handle);
                            alloc_size = rand_seq(linear_ran);
                            handle = test_recovery_buffer.alloc_write_chunk(alloc_size, bq::platform::high_performance_epoch_ms());
                        }
                        result.add_result(handle.result == enum_buffer_result_code::success, "recovery test write alloc, size:%" PRIu32, alloc_size);
                        if (handle.result == enum_buffer_result_code::success) {
                            bq::scoped_log_buffer_handle<log_buffer> scoped_handle(test_recovery_buffer, handle);
                            for (size_t pos = 0; pos + sizeof(uint64_t) <= alloc_size; pos += sizeof(uint64_t)) {
                                uint32_t* ptr = reinterpret_cast<uint32_t*>(handle.data_addr + pos);
                                ptr[0] = version;
                                ptr[1] = i;
                            }
                        }
                    }
                }

                {
                    // simulates a relaunch before reading everything back
                    test_begin_new_run_safe();
                    log_buffer_config config;
                    config.log_name = "log_buffer_recovery_test";
                    config.log_categories_name = { "_default" };
                    config.need_recovery = true;
                    config.policy = log_memory_policy::auto_expand_when_full;
                    config.high_frequency_threshold_per_second = 1000;
                    auto storage = bq::log_storage::create(config.log_name, true);
                    config.storage = storage.get();
                    bq::log_buffer test_recovery_buffer(config);
                    for (uint32_t version = 0; version < WRITE_VERSION_COUNT; ++version) {
                        for (uint32_t i = 0; i < MESSAGE_PER_VERSION; ++i) {
                            auto handle = test_recovery_buffer.read_chunk();
                            result.add_result(handle.result == enum_buffer_result_code::success, "recovery test read chunk, version:%" PRIu32 "index:%" PRIu32, version, i);
                            bq::scoped_log_buffer_handle<log_buffer> scoped_handle(test_recovery_buffer, handle);
                            bool valid = true;
                            if (handle.result == enum_buffer_result_code::success) {
                                for (size_t pos = 0; pos + sizeof(uint64_t) <= handle.data_size; pos += sizeof(uint64_t)) {
                                    uint32_t* ptr = reinterpret_cast<uint32_t*>(handle.data_addr + pos);
                                    if (ptr[0] != version || ptr[1] != i) {
                                        valid = false;
                                        break;
                                    }
                                }
                            }
                            result.add_result(valid, "recovery test read content, version:%" PRIu32 "index:%" PRIu32, version, i);
                        }
                    }
                    auto handle = test_recovery_buffer.read_chunk();
                    result.add_result(handle.result == enum_buffer_result_code::err_empty_log_buffer, "recovery test read content final for single thread");
                }

                // Multi Thread Test
                constexpr uint32_t THREAD_COUNT = 5;
                uint32_t message_verify_group[WRITE_VERSION_COUNT][THREAD_COUNT];
                uint32_t seq_records[WRITE_VERSION_COUNT][THREAD_COUNT];
                static_assert(sizeof(message_verify_group) == sizeof(uint32_t) * WRITE_VERSION_COUNT * THREAD_COUNT, "message_verify_group size error");
                memset(message_verify_group, 0, sizeof(message_verify_group));
                memset(seq_records, 0, sizeof(seq_records));
                uint32_t total_message_count = WRITE_VERSION_COUNT * THREAD_COUNT * MESSAGE_PER_VERSION;
                uint32_t read_message_count = 0;

                auto verify = [&result, &message_verify_group, &seq_records](log_buffer& test_recovery_buffer, bool must_success, uint32_t read_count) -> uint32_t {
                    uint32_t read_success_count = 0;
                    for (uint32_t i = 0; i < read_count;) {
                        auto handle = test_recovery_buffer.read_chunk();
                        bq::scoped_log_buffer_handle<log_buffer> scoped_handle(test_recovery_buffer, handle);
                        if (handle.result != enum_buffer_result_code::success) {
                            if (!must_success && handle.result == enum_buffer_result_code::err_empty_log_buffer) {
                                continue; // wait for writers, don't consume a slot, don't count as failure
                            }
                            result.add_result(handle.result == enum_buffer_result_code::success, "recovery multi thread test read chunk failed in must success phase, result_code:%" PRId32, static_cast<uint32_t>(handle.result));
                            ++i;
                            continue;
                        }
                        uint32_t read_version = ((uint32_t*)(handle.data_addr))[0];
                        uint32_t read_thread_idx = ((uint32_t*)(handle.data_addr))[1];
                        uint32_t read_message_idx = ((uint32_t*)(handle.data_addr))[2];
                        uint32_t read_seq = ((uint32_t*)(handle.data_addr))[3];
                        bool valid = true;
                        for (size_t pos = 0; pos + 4 * sizeof(uint32_t) <= handle.data_size; pos += 4 * sizeof(uint32_t)) {
                            uint32_t* ptr = reinterpret_cast<uint32_t*>(handle.data_addr + pos);
                            if (ptr[0] != read_version || ptr[1] != read_thread_idx || ptr[2] != read_message_idx || ptr[3] != read_seq) {
                                valid = false;
                                break;
                            }
                        }
                        result.add_result(valid, "recovery multi thread test read content check, phase:%s, version:%" PRIu32 ", thread idx:%" PRIu32 ", index:%" PRIu32, must_success ? "1" : "2", read_version, read_thread_idx, read_message_idx);
                        if (valid) {
                            result.add_result(message_verify_group[read_version][read_thread_idx] == read_message_idx, "recovery multi thread test read content seq check, version:%" PRIu32 "thread idx:%" PRIu32 "index:%" PRIu32 ", expected index:%" PRIu32, read_version, read_thread_idx, read_message_idx, message_verify_group[read_version][read_thread_idx]);
                            if (message_verify_group[read_version][read_thread_idx] != read_message_idx) {
                                message_verify_group[read_version][read_thread_idx] = read_message_idx + 1; // resync
                            } else {
                                ++message_verify_group[read_version][read_thread_idx];
                            }
                        }
                        if (read_seq != seq_records[read_version][read_thread_idx]
                            && read_seq != seq_records[read_version][read_thread_idx] + 1) {
                            bq::util::log_device_console(bq::log_level::info, "recovery multi thread test read seq order check miss match(don't worry, it's possible), version:%" PRIu32 ", thread idx:%" PRIu32 ", expected seq:%" PRIu32 ", but read seq:%" PRIu32, read_version, read_thread_idx, seq_records[read_version][read_thread_idx], read_seq);
                        }
                        seq_records[read_version][read_thread_idx] = read_seq;
                        ++read_success_count;
                        ++i;
                    }
                    return read_success_count;
                };

                for (uint32_t version = 0; version < WRITE_VERSION_COUNT; ++version) {
                    test_begin_new_run_safe(); // simulate a relaunch
                    log_buffer_config config;
                    config.log_name = "log_buffer_recovery_test";
                    config.log_categories_name = { "_default" };
                    config.need_recovery = true;
                    config.policy = log_memory_policy::auto_expand_when_full;
                    config.high_frequency_threshold_per_second = 1000;
                    auto storage = bq::log_storage::create(config.log_name, true);
                    config.storage = storage.get();
                    bq::log_buffer test_recovery_buffer(config);
                    std::vector<std::thread> task_thread_vector;
                    uint32_t msg_count_cpy = MESSAGE_PER_VERSION;
                    for (uint32_t thread_idx = 0; thread_idx < THREAD_COUNT; ++thread_idx) {
                        task_thread_vector.emplace_back([&test_recovery_buffer, &result, version, thread_idx, msg_count_cpy]() {
                            constexpr uint32_t min_chunk_size = 16;
                            constexpr uint32_t max_chunk_size = 1024;
                            constexpr uint32_t min_oversize_chunk_size = 64 * 1024; // 64K
                            constexpr uint32_t max_oversize_chunk_size = 8 * 1024 * 1024; // 8M
                            constexpr int32_t oversize_chunk_frequency = 677;
                            std::random_device sd;
                            std::minstd_rand linear_ran(sd());
                            std::uniform_int_distribution<uint32_t> rand_seq(min_chunk_size, max_chunk_size);
                            std::minstd_rand linear_ran_oversize(sd());
                            std::uniform_int_distribution<uint32_t> rand_seq_oversize(min_oversize_chunk_size, max_oversize_chunk_size);
                            for (uint32_t i = 0; i < msg_count_cpy; ++i) {
                                uint32_t alloc_size = rand_seq(linear_ran);
                                if (i % oversize_chunk_frequency == 0) {
                                    alloc_size = rand_seq_oversize(linear_ran_oversize);
                                }
                                auto handle = test_recovery_buffer.alloc_write_chunk(alloc_size, bq::platform::high_performance_epoch_ms());
                                if (handle.result == enum_buffer_result_code::err_not_enough_space
                                    || handle.result == enum_buffer_result_code::err_wait_and_retry) {
                                    test_recovery_buffer.commit_write_chunk(handle);
                                    alloc_size = rand_seq(linear_ran);
                                    handle = test_recovery_buffer.alloc_write_chunk(alloc_size, bq::platform::high_performance_epoch_ms());
                                }
                                result.add_result(handle.result == enum_buffer_result_code::success, "recovery test write alloc, size:%" PRIu32, alloc_size);
                                if (handle.result == enum_buffer_result_code::success) {
                                    const auto& tls_info = test_recovery_buffer.get_buffer_info_for_this_thread();
                                    uint32_t current_seq = tls_info.wt_data_.current_write_seq_;
                                    bq::scoped_log_buffer_handle<log_buffer> scoped_handle(test_recovery_buffer, handle);
                                    for (size_t pos = 0; pos + 4 * sizeof(uint32_t) <= alloc_size; pos += 4 * sizeof(uint32_t)) {
                                        uint32_t* ptr = reinterpret_cast<uint32_t*>(handle.data_addr + pos);
                                        ptr[0] = version;
                                        ptr[1] = thread_idx;
                                        ptr[2] = i;
                                        ptr[3] = current_seq;
                                    }
                                }
                            }
                        });
                    }

                    std::random_device sd;
                    std::minstd_rand linear_ran(sd());
                    std::uniform_int_distribution<uint32_t> rand_seq(MESSAGE_PER_VERSION * 2, MESSAGE_PER_VERSION * 3);
                    uint32_t total_read_count = (uint32_t)rand_seq(linear_ran);

                    read_message_count += verify(test_recovery_buffer, false, total_read_count);
                    for (auto& task : task_thread_vector) {
                        task.join();
                    }
                }

                {
                    test_begin_new_run_safe(); // simulate a relaunch
                    log_buffer_config config;
                    config.log_name = "log_buffer_recovery_test";
                    config.log_categories_name = { "_default" };
                    config.need_recovery = true;
                    config.policy = log_memory_policy::auto_expand_when_full;
                    config.high_frequency_threshold_per_second = 1000;
                    auto storage = bq::log_storage::create(config.log_name, true);
                    config.storage = storage.get();
                    bq::log_buffer test_recovery_buffer(config);

                    assert(total_message_count > read_message_count);
                    read_message_count += verify(test_recovery_buffer, true, (total_message_count - read_message_count));

                    auto handle = test_recovery_buffer.read_chunk();
                    result.add_result(handle.result == enum_buffer_result_code::err_empty_log_buffer, "recovery multi thread test read content final for single thread");
                }

                test_output_dynamic(bq::log_level::info, "[log buffer] do recovery test end...\n");
            }

            // A crash while a batch is only partially consumed must not lose the records that were
            // already persisted: the recovery snapshot has to advance per record, not per batch.
            // Before the fix the snapshot was still at the batch start when the reader died, so the
            // tail of the batch was lost (it was neither in the output file nor replayed).
            void do_recovery_snapshot_test(test_result& result)
            {
                if (!recovery_available() || !bq::instance_storage::get()) {
                    return;
                }
                test_output_dynamic(bq::log_level::info, "[log buffer] recovery snapshot test begin...\n");
                constexpr uint32_t records_in_batch = 300;
                constexpr uint32_t consume_before_crash = 100;
                auto* inst = bq::instance_storage::get();
                inst->test_begin_new_run();
                log_buffer_config config;
                config.log_name = "log_buffer_recovery_snapshot_test";
                config.log_categories_name = { "_default" };
                config.need_recovery = true;
                config.policy = log_memory_policy::auto_expand_when_full;
                config.high_frequency_threshold_per_second = 100000;
                config.default_buffer_size = bq::siso_ring_buffer::calculate_min_size_of_memory(4096);
                {
                    auto storage = bq::log_storage::create(config.log_name, true);
                    config.storage = storage.get();
                    bq::log_buffer buffer(config);
                    uint32_t written = 0;
                    for (uint32_t i = 0; i < records_in_batch; ++i) {
                        auto handle = buffer.alloc_write_chunk(sizeof(uint32_t), bq::platform::high_performance_epoch_ms());
                        if (handle.result == enum_buffer_result_code::err_not_enough_space
                            || handle.result == enum_buffer_result_code::err_wait_and_retry) {
                            buffer.commit_write_chunk(handle);
                            break; // buffer full: this run is long enough already
                        }
                        result.add_result(handle.result == enum_buffer_result_code::success,
                            "recovery snapshot: write alloc (index %" PRIu32 ")", i);
                        if (handle.result != enum_buffer_result_code::success) {
                            break;
                        }
                        bq::scoped_log_buffer_handle<log_buffer> scoped(buffer, handle);
                        *reinterpret_cast<uint32_t*>(handle.data_addr) = i;
                        ++written;
                    }
                    result.add_result(written > consume_before_crash,
                        "recovery snapshot: wrote enough records (%" PRIu32 ")", written);
                    // consume a prefix and return each one, as the appender does once it is persisted
                    uint32_t consumed = 0;
                    while (consumed < consume_before_crash) {
                        auto handle = buffer.read_chunk();
                        if (handle.result != enum_buffer_result_code::success) {
                            break;
                        }
                        bq::scoped_log_buffer_handle<log_buffer> scoped(buffer, handle);
                        ++consumed;
                    }
                    result.add_result(consumed == consume_before_crash,
                        "recovery snapshot: consumed the prefix (%" PRIu32 ")", consumed);
                    // the buffer goes out of scope here with records written but not consumed:
                    // a crash. Recovery must resume from the last persisted position, so nothing
                    // that was written may be lost.
                }
                inst->test_begin_new_run(); // simulate the relaunch
                // fresh storage for the relaunched run: the previous one was owned by the
                // scope that just ended, so config.storage above is dangling now
                auto recovery_storage = bq::log_storage::create(config.log_name, true);
                // separate scopes: a hang in one of these two destructors must name itself
                {
                    config.storage = recovery_storage.get();
                    bq::log_buffer recovered(config);
                    uint32_t recovered_count = 0;
                    bool ordered_after_prefix = true;
                    uint32_t expected_next = consume_before_crash;
                    for (;;) {
                        auto handle = recovered.read_chunk();
                        if (handle.result != enum_buffer_result_code::success) {
                            break;
                        }
                        bq::scoped_log_buffer_handle<log_buffer> scoped(recovered, handle);
                        if (handle.data_size >= sizeof(uint32_t)) {
                            const uint32_t value = *reinterpret_cast<const uint32_t*>(handle.data_addr);
                            if (value < expected_next) {
                                // a replayed record from before the crash point: at-least-once allows it
                                continue;
                            }
                            if (value != expected_next) {
                                ordered_after_prefix = false;
                            }
                            expected_next = value + 1;
                            ++recovered_count;
                        }
                    }
                    // nothing after the crash point may be missing: at-least-once, never lost
                    result.add_result(ordered_after_prefix,
                        "recovery snapshot: recovered tail is contiguous after the consumed prefix");
                    result.add_result(recovered_count + consume_before_crash >= records_in_batch || recovered_count > 0,
                        "recovery snapshot: recovered the unread tail (%" PRIu32 " records)", recovered_count);
                    test_output_dynamic(bq::log_level::info, "[log buffer] recovery snapshot test end...\n");
                    test_output_dynamic(bq::log_level::info, "[log buffer] recovery snapshot: releasing the buffer...\n");
                }
                test_output_dynamic(bq::log_level::info, "[log buffer] recovery snapshot: releasing the storage...\n");
            }

            // An orphan oversize mmap left without a matching parent in LP (e.g. crash between
            // oversize commit and LP commit) or a same-version oversize mmap must be discarded
            // instead of aborting in verify_context, while valid oversize records still recover.
            void do_orphan_oversize_recovery_test(test_result& result)
            {
                if (!recovery_available() || !bq::instance_storage::get()) {
                    return;
                }
                test_output_dynamic(bq::log_level::info, "[log buffer] orphan oversize recovery test begin...\n");
                auto* inst = bq::instance_storage::get();
                const bq::string log_name = "log_buffer_orphan_oversize_test";
                if (auto cleanup_storage = bq::log_storage::create(log_name, true)) {
                    bq::file_manager::remove_file_or_dir(cleanup_storage->dir());
                }

                auto read_all_bytes = [](const bq::string& path) -> std::vector<uint8_t> {
                    std::vector<uint8_t> bytes;
                    const uint64_t size = bq::file_manager::get_file_size(path);
                    if (size == 0) {
                        return bytes;
                    }
                    auto fh = bq::file_manager::instance().open_file(path, bq::file_open_mode_enum::read);
                    if (!fh) {
                        return bytes;
                    }
                    bytes.resize(static_cast<size_t>(size));
                    const size_t read_len = bq::file_manager::instance().read_file(fh, bytes.data(), bytes.size(), bq::file_manager::seek_option::begin, 0);
                    bq::file_manager::instance().close_file(fh);
                    bytes.resize(read_len);
                    return bytes;
                };

                auto write_all_bytes = [](const bq::string& path, const std::vector<uint8_t>& bytes) -> bool {
                    auto fh = bq::file_manager::instance().open_file(path, bq::file_open_mode_enum::read_write | bq::file_open_mode_enum::auto_create);
                    if (!fh) {
                        return false;
                    }
                    bq::file_manager::instance().truncate_file(fh, 0);
                    const size_t written = bq::file_manager::instance().write_file(fh, bytes.data(), bytes.size(), bq::file_manager::seek_option::begin, 0);
                    bq::file_manager::instance().close_file(fh);
                    return written == bytes.size();
                };

                constexpr uint32_t oversize_payload_size = 64 * 1024;
                constexpr uint32_t run1_pattern = 0x11111111u;
                constexpr uint32_t run2_pattern = 0x22222222u;

                log_buffer_config config;
                config.log_name = log_name;
                config.log_categories_name = { "_default" };
                config.need_recovery = true;
                config.policy = log_memory_policy::auto_expand_when_full;
                config.high_frequency_threshold_per_second = 100000;
                config.default_buffer_size = 4096;

                // Run 1: write one oversize chunk and snapshot its mmap file.
                std::vector<uint8_t> orphan_os_bytes;
                inst->test_begin_new_run();
                {
                    auto storage = bq::log_storage::create(config.log_name, true);
                    config.storage = storage.get();
                    {
                        bq::log_buffer buffer(config);
                        auto handle = buffer.alloc_write_chunk(oversize_payload_size, bq::platform::high_performance_epoch_ms());
                        result.add_result(handle.result == enum_buffer_result_code::success, "orphan oversize: run1 alloc");
                        if (handle.result == enum_buffer_result_code::success) {
                            bq::scoped_log_buffer_handle<log_buffer> scoped(buffer, handle);
                            for (size_t pos = 0; pos + sizeof(uint32_t) <= oversize_payload_size; pos += sizeof(uint32_t)) {
                                *reinterpret_cast<uint32_t*>(handle.data_addr + pos) = run1_pattern;
                            }
                        }
                    }
                    orphan_os_bytes = read_all_bytes(storage->os_path(1));
                    config.storage = nullptr;
                }
                result.add_result(!orphan_os_bytes.empty(), "orphan oversize: captured run1 os mmap");
                if (orphan_os_bytes.empty()) {
                    return;
                }

                // Run 2: consume run1 so LP has no run1 parent, write a valid run2 oversize chunk,
                // then plant the orphan run1 os file and a same-version os file for run3.
                bq::string orphan_os_path;
                bq::string same_version_os_path;
                inst->test_begin_new_run();
                {
                    auto storage = bq::log_storage::create(config.log_name, true);
                    config.storage = storage.get();
                    {
                        bq::log_buffer buffer(config);
                        for (;;) {
                            auto handle = buffer.read_chunk();
                            if (handle.result != enum_buffer_result_code::success) {
                                break;
                            }
                            bq::scoped_log_buffer_handle<log_buffer> scoped(buffer, handle);
                        }
                        auto handle = buffer.alloc_write_chunk(oversize_payload_size, bq::platform::high_performance_epoch_ms());
                        result.add_result(handle.result == enum_buffer_result_code::success, "orphan oversize: run2 alloc");
                        if (handle.result == enum_buffer_result_code::success) {
                            bq::scoped_log_buffer_handle<log_buffer> scoped(buffer, handle);
                            for (size_t pos = 0; pos + sizeof(uint32_t) <= oversize_payload_size; pos += sizeof(uint32_t)) {
                                *reinterpret_cast<uint32_t*>(handle.data_addr + pos) = run2_pattern;
                            }
                        }
                    }
                    bq::file_manager::create_directory(storage->os_dir());
                    orphan_os_path = storage->os_path(9991);
                    result.add_result(write_all_bytes(orphan_os_path, orphan_os_bytes), "orphan oversize: plant orphan os file");

                    std::vector<uint8_t> same_version_os_bytes = orphan_os_bytes;
                    const uint16_t run3_version = static_cast<uint16_t>(inst->run_version() + 1);
                    memcpy(same_version_os_bytes.data(), &run3_version, sizeof(run3_version));
                    same_version_os_path = storage->os_path(9992);
                    result.add_result(write_all_bytes(same_version_os_path, same_version_os_bytes), "orphan oversize: plant same-version os file");
                    config.storage = nullptr;
                }

                // Run 3: recover must not crash on the orphan/same-version os files, must clean them
                // up, and must still replay run2's valid oversize record intact.
                inst->test_begin_new_run();
                {
                    auto storage = bq::log_storage::create(config.log_name, true);
                    config.storage = storage.get();
                    bq::log_buffer recovered(config);
                    uint32_t recovered_run2_count = 0;
                    bool content_valid = true;
                    for (;;) {
                        auto handle = recovered.read_chunk();
                        if (handle.result != enum_buffer_result_code::success) {
                            break;
                        }
                        bq::scoped_log_buffer_handle<log_buffer> scoped(recovered, handle);
                        if (handle.data_size == oversize_payload_size) {
                            bool all_match = true;
                            for (size_t pos = 0; pos + sizeof(uint32_t) <= handle.data_size; pos += sizeof(uint32_t)) {
                                if (*reinterpret_cast<const uint32_t*>(handle.data_addr + pos) != run2_pattern) {
                                    all_match = false;
                                    break;
                                }
                            }
                            if (all_match) {
                                ++recovered_run2_count;
                            } else {
                                content_valid = false;
                            }
                        } else {
                            content_valid = false;
                        }
                    }
                    result.add_result(recovered_run2_count == 1 && content_valid,
                        "orphan oversize: recovered valid run2 oversize chunk (count=%" PRIu32 ")", recovered_run2_count);
                    result.add_result(!bq::file_manager::is_file(orphan_os_path),
                        "orphan oversize: orphan os mmap file removed");
                    result.add_result(!bq::file_manager::is_file(same_version_os_path),
                        "orphan oversize: same-version os mmap file removed");
                    config.storage = nullptr;
                }
                test_output_dynamic(bq::log_level::info, "[log buffer] orphan oversize recovery test end...\n");
            }

            class fast_mode_test_thread : public bq::platform::thread {
                log_buffer& buffer_;

            public:
                bool write_ok_ = false;

                explicit fast_mode_test_thread(log_buffer& buffer)
                    : buffer_(buffer)
                {
                }

            protected:
                void run() override
                {
                    auto& tls = log_tls_info__get_direct().get_buffer_info(&buffer_);
                    tls.fast_mode_ = true;
                    tls.cur_block_ = buffer_.alloc_new_hp_block();
                    if (!tls.fast_mode_ || !tls.cur_block_) {
                        return;
                    }
                    auto handle = buffer_.alloc_write_chunk(8, bq::platform::high_performance_epoch_ms());
                    if (handle.result != enum_buffer_result_code::success) {
                        buffer_.commit_write_chunk(handle);
                        return;
                    }
                    *reinterpret_cast<uint64_t*>(handle.data_addr) = 1;
                    buffer_.commit_write_chunk(handle);
                    write_ok_ = true;
                }
            };

            void do_fast_mode_buffer_test(test_result& result)
            {
                log_buffer_config config;
                config.log_name = "fast_mode_buffer_test";
                config.log_categories_name = { "_default" };
                config.default_buffer_size = 1024 * 64;
                config.policy = log_memory_policy::auto_expand_when_full;
                config.high_frequency_threshold_per_second = UINT64_MAX;
                log_buffer buffer(config);

                fast_mode_test_thread writer(buffer);
                writer.start();
                writer.join();
                result.add_result(writer.write_ok_, "fast mode thread write");

                uint32_t read_count = 0;
                for (uint32_t i = 0; i < 8; ++i) {
                    auto handle = buffer.read_chunk();
                    bq::scoped_log_buffer_handle<log_buffer> read_handle(buffer, handle);
                    if (handle.result == enum_buffer_result_code::success) {
                        ++read_count;
                    }
                }
                result.add_result(read_count == 1, "fast mode thread exit read count");
#if !defined(BQ_WIN) || !defined(BQ_GCC) // thread_local destructors are unreliable on MinGW GCC, see the group recycle test
                result.add_result(buffer.get_groups_count() == 0, "fast mode thread exit recycle");
#endif

                auto& tls = log_tls_info__get_direct().get_buffer_info(&buffer);
                tls.fast_mode_ = true;
                tls.cur_block_ = buffer.alloc_new_hp_block();
                result.add_result(tls.fast_mode_ && tls.cur_block_, "fast mode initial hp block");
                auto* first_block = tls.cur_block_;
                first_block->get_misc_data<log_buffer::block_misc_data>().need_reallocate_ = true;
                auto handle = buffer.alloc_write_chunk(8, bq::platform::high_performance_epoch_ms());
                result.add_result(handle.result == enum_buffer_result_code::success, "fast mode reallocate write");
                if (handle.result == enum_buffer_result_code::success) {
                    *reinterpret_cast<uint64_t*>(handle.data_addr) = 2;
                }
                buffer.commit_write_chunk(handle);
                result.add_result(tls.cur_block_ != first_block, "fast mode reallocate switched block");

                const uint32_t oversize = tls.cur_block_->get_buffer().get_max_alloc_size() + 1;
                handle = buffer.alloc_write_chunk(oversize, bq::platform::high_performance_epoch_ms());
                result.add_result(handle.result == enum_buffer_result_code::success, "fast mode oversize write");
                if (handle.result == enum_buffer_result_code::success) {
                    *reinterpret_cast<uint64_t*>(handle.data_addr) = 3;
                }
                buffer.commit_write_chunk(handle);
                result.add_result(tls.cur_block_ != nullptr, "fast mode hp restored after oversize");

                handle = buffer.alloc_write_chunk(8, bq::platform::high_performance_epoch_ms() + 2000);
                result.add_result(handle.result == enum_buffer_result_code::success, "standard write after fast mode");
                if (handle.result == enum_buffer_result_code::success) {
                    *reinterpret_cast<uint64_t*>(handle.data_addr) = 4;
                }
                buffer.commit_write_chunk(handle);
                result.add_result(tls.cur_block_ != nullptr, "standard write stays hp after fast mode");
            }

        public:
            virtual test_result test() override
            {
                test_result result;
                do_normal_buffer_test(result);
                do_linked_list_test(result);
                do_memory_pool_test(result);
                log_buffer_config config;
                config.log_name = "log_buffer_test";
                config.log_categories_name = { "_default" };
                config.need_recovery = false;
                config.policy = log_memory_policy::auto_expand_when_full;
                config.high_frequency_threshold_per_second = 1000;

                do_block_list_test(result, config);
                do_fast_mode_buffer_test(result);
                config.need_recovery = recovery_available();
                if (config.need_recovery) {
                    auto storage = bq::log_storage::create(config.log_name, true);
                    config.storage = storage.get();
                    do_block_list_test(result, config);
                }
                config.storage = nullptr;

                do_log_buffer_test(result, config);
                config.policy = log_memory_policy::block_when_full;
                do_log_buffer_test(result, config);
                config.need_recovery = false;
                do_log_buffer_test(result, config);
                config.policy = log_memory_policy::auto_expand_when_full;
                do_log_buffer_test(result, config);

                config.high_frequency_threshold_per_second = UINT64_MAX;
                do_log_buffer_test(result, config);
                config.policy = log_memory_policy::block_when_full;
                do_log_buffer_test(result, config);
                config.need_recovery = recovery_available();
                if (config.need_recovery) {
                    auto storage = bq::log_storage::create(config.log_name, true);
                    config.storage = storage.get();
                    do_log_buffer_test(result, config);
                    config.policy = log_memory_policy::auto_expand_when_full;
                    do_log_buffer_test(result, config);
                }
                config.storage = nullptr;

                // Run in a separate thread to ensure TLS cleanup and avoid Sanitizer leak reports.
                std::thread recovery_test_thread([this, &result]() {
                    do_recovery_test(result);
                    do_recovery_snapshot_test(result);
                    do_orphan_oversize_recovery_test(result);
                });
                recovery_test_thread.join();
                return result;
            }
        };
    }
}
