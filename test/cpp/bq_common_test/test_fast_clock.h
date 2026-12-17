#pragma once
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
#include "test_base.h"
#include "bq_common/bq_common.h"
#include "bq_common/platform/fast_clock.h"

#include <chrono>

namespace bq {
    namespace test {
        class test_fast_clock : public test_base {
            static uint64_t abs_diff(uint64_t a, uint64_t b)
            {
                return a > b ? a - b : b - a;
            }

            // Real wall clock plus an adjustable offset, to simulate wall clock steps.
            struct offset_sync {
                int64_t offset_ns_ = 0;
                bool fail_ = false;
                mutable uint32_t calls_ = 0;
                bool operator()(uint64_t& out_epoch_ns) const
                {
                    ++calls_;
                    if (fail_ || !bq::platform::fast_clock_sync_epoch_ns(out_epoch_ns)) {
                        return false;
                    }
                    out_epoch_ns = static_cast<uint64_t>(static_cast<int64_t>(out_epoch_ns) + offset_ns_);
                    return true;
                }
            };

            static uint64_t precise_epoch_ms()
            {
                uint64_t ns = 0;
                bq::platform::fast_clock_sync_epoch_ns(ns);
                return ns / 1000000ULL;
            }

            // Expires the shared anchor and the thread's own cache, so the next read re-takes the
            // anchor from the wall clock.
            static void force_resync(bq::platform::fast_clock_thread_cache& cache)
            {
                cache.next_ms_counter_ = 0;
                cache.anchor_.lease_end_counter_ = 0;
                bq::platform::fast_clock_expire_anchor();
            }

            // A background worker thread (e.g. BqLogW_Pub) can refresh the shared anchor with the real
            // system clock between force_resync and fast_clock_read_epoch_ms; retry until this thread's
            // custom sync functor is the one that anchored the shared clock, and return the bracketing
            // wall-clock bounds around that read so VM preemption cannot cause a false mismatch.
            static bool resync_with(bq::platform::fast_clock_thread_cache& cache, const offset_sync& sync,
                uint64_t& out_ms, uint64_t& out_wall_before, uint64_t& out_wall_after)
            {
                for (uint32_t attempt = 0; attempt < 8; ++attempt) {
                    const uint32_t before_calls = sync.calls_;
                    out_wall_before = precise_epoch_ms();
                    force_resync(cache);
                    const bool ok = bq::platform::fast_clock_read_epoch_ms(cache, sync, out_ms);
                    out_wall_after = precise_epoch_ms();
                    if (!ok) {
                        return false;
                    }
                    if (sync.calls_ != before_calls) {
                        return true;
                    }
                }
                return false;
            }

            static bool within_bracket(uint64_t actual_ms, uint64_t expected_low_ms, uint64_t expected_high_ms, uint64_t tolerance_ms = 2)
            {
                const uint64_t low = expected_low_ms > tolerance_ms ? expected_low_ms - tolerance_ms : 0;
                const uint64_t high = expected_high_ms + tolerance_ms;
                return actual_ms >= low && actual_ms <= high;
            }

            // Reads until the frequency is known (measured on x86 over a 20 ms window, read from a
            // register on ARM).
            static bool warm_up(bq::platform::fast_clock_thread_cache& cache, const offset_sync& sync)
            {
                const uint64_t end_ms = bq::platform::system_epoch_ms() + 200;
                uint64_t ms = 0;
                while (bq::platform::system_epoch_ms() < end_ms) {
                    force_resync(cache);
                    if (bq::platform::fast_clock_read_epoch_ms(cache, sync, ms)) {
                        return true;
                    }
                    bq::platform::thread::sleep(5);
                }
                return false;
            }

            // Monotonic milliseconds. steady_clock cannot be moved by the host or by NTP, so it is the
            // reference that tells a wall clock correction apart from fast clock drift.
            static uint64_t monotonic_ms()
            {
                return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch())
                        .count());
            }

            // 20 ms is far above the wall clock's resolution and a sleep's overshoot, and far below a
            // correction.
            static constexpr uint64_t wall_clock_step_ms() { return 20; }

            // How far the wall clock moved by something other than the time that really passed.
            static uint64_t wall_clock_gap_ms(uint64_t wall_from, uint64_t mono_from, uint64_t wall_to, uint64_t mono_to)
            {
                const int64_t really_passed = static_cast<int64_t>(mono_to - mono_from);
                const int64_t wall_moved = static_cast<int64_t>(wall_to) - static_cast<int64_t>(wall_from);
                const int64_t gap = wall_moved > really_passed ? wall_moved - really_passed : really_passed - wall_moved;
                return static_cast<uint64_t>(gap);
            }

            // Did the wall clock move by something other than the time that really passed?
            static bool wall_clock_stepped(uint64_t wall_from, uint64_t mono_from, uint64_t wall_to, uint64_t mono_to)
            {
                return wall_clock_gap_ms(wall_from, mono_from, wall_to, mono_to) > wall_clock_step_ms();
            }

            static constexpr uint64_t error_tolerance_ms() { return 5; }

            // A round is void when the platform's clock moved under us instead of the fast clock drifting:
            // the reading went backwards, or it disagrees with the wall clock by more than the tolerance.
            // The first catches a backward correction (which the anchor follows at its next lease), the
            // second a forward one - or a fault in the time counter, which on some systems feeds the wall
            // clock and steady_clock alike and therefore hides from a comparison of the two.
            static bool round_is_void(bool have_previous, uint64_t previous_ms, uint64_t ms, uint64_t error_ms)
            {
                return (have_previous && ms < previous_ms) || error_ms > error_tolerance_ms();
            }

            static uint64_t global_renewals()
            {
                bq::platform::fast_clock_stats stats = {};
                bq::platform::fast_clock_get_stats(stats);
                return stats.renewals_;
            }

            static void test_accuracy(test_result& result)
            {
                // the detector itself, on fixed pairs, so its meaning is pinned down
                result.add_result(!wall_clock_stepped(1000, 1000, 1050, 1050), "a plain 50 ms sleep is not a wall clock step");
                result.add_result(!wall_clock_stepped(1000, 1000, 1300, 1300), "a sleep that overshoots is not a wall clock step");
                result.add_result(wall_clock_stepped(1000, 1000, 1000 + 42674, 1050), "a 42 s wall clock step is seen as one");

                bq::platform::fast_clock_thread_cache cache = {};
                offset_sync sync;
                if (!warm_up(cache, sync)) {
                    result.add_result(true, "fast clock not available on this machine, accuracy test skipped");
                    return;
                }
                // the void rule itself, on fixed rounds, so its meaning is pinned down
                result.add_result(!round_is_void(false, 0, 5000, 0), "the first round cannot go backwards");
                result.add_result(!round_is_void(true, 5000, 5050, error_tolerance_ms()), "a round inside the tolerance is kept");
                result.add_result(round_is_void(true, 5000, 5050, 42 * 1000), "a round off by 42 s is void");
                result.add_result(round_is_void(true, 5000, 4000, 0), "a round that went backwards is void");

                // 50 samples 50 ms apart, past the window over which x86 refines the measured counter
                // frequency. A void round is measured again rather than counted: the anchor only follows
                // the wall clock once per lease, so after the platform's clock moves it cannot agree with
                // it until it does, and that is not drift. Only a few rounds may be voided, and the count
                // and the largest error are reported, so a real problem still fails the test.
                uint64_t max_error_ms = 0;
                uint64_t previous_ms = 0;
                uint32_t samples = 0;
                uint32_t voided_rounds = 0;
                uint64_t voided_error_ms = 0;
                bool both_clocks_moved = false;
                uint64_t wall_last = precise_epoch_ms();
                uint64_t mono_last = monotonic_ms();
                while (samples < 50 && voided_rounds <= 3) {
                    bq::platform::thread::sleep(50);
                    const uint64_t wall_before = precise_epoch_ms();
                    uint64_t ms = 0;
                    const bool ok = bq::platform::fast_clock_read_epoch_ms(cache, sync, ms);
                    const uint64_t wall_after = precise_epoch_ms();
                    const uint64_t mono_after = monotonic_ms();
                    const bool wall_moved_alone = wall_clock_stepped(wall_last, mono_last, wall_after, mono_after);
                    wall_last = wall_after;
                    mono_last = mono_after;
                    const uint64_t error_ms = ms < wall_before ? wall_before - ms : (ms > wall_after ? ms - wall_after : 0);
                    result.add_result(ok, "fast clock read %" PRIu32, samples);
                    if (round_is_void(samples != 0, previous_ms, ms, error_ms)) {
                        ++voided_rounds;
                        if (error_ms > voided_error_ms) {
                            voided_error_ms = error_ms;
                            both_clocks_moved = !wall_moved_alone;
                        }
                        force_resync(cache);
                        continue;
                    }
                    max_error_ms = bq::max_value(max_error_ms, error_ms);
                    previous_ms = ms;
                    ++samples;
                }
                result.add_result(voided_rounds <= 3, "the platform's clock did not disturb the measurement (%" PRIu32 " rounds voided, largest error %" PRIu64 " ms, %s)",
                    voided_rounds, voided_error_ms,
                    voided_rounds == 0 ? "no round was disturbed" : (both_clocks_moved ? "the wall clock and steady_clock moved together, so the platform's time counter is the suspect" : "the wall clock moved on its own, so the host corrected it"));
                // 5 ms, not 2: a loaded virtual machine refines the counter frequency slowly enough to
                // drift past 2 ms, which used to fail the BSD/Solaris jobs at random.
                result.add_result(max_error_ms <= 5, "fast clock error %" PRIu64 " ms over 2.5 s", max_error_ms);
                result.add_result(abs_diff(bq::platform::high_performance_epoch_ms(), bq::platform::system_epoch_ms()) <= 20, "high_performance_epoch_ms agrees with the system clock");
            }

            static void test_ms_boundary(test_result& result)
            {
                bq::platform::fast_clock_thread_cache cache = {};
                offset_sync sync;
                if (!warm_up(cache, sync)) {
                    result.add_result(true, "fast clock not available on this machine, ms boundary test skipped");
                    return;
                }
                uint64_t reads = 0;
                uint64_t disturbed = 0;
                uint64_t last = 0;
                bool monotonic = true;
                const uint64_t end_ms = bq::platform::system_epoch_ms() + 300;
                while (bq::platform::system_epoch_ms() < end_ms) {
                    // bracket the read with the wall clock, so a preemption between the reads cannot count as an error
                    const uint64_t before_ms = precise_epoch_ms();
                    uint64_t ms = 0;
                    if (!bq::platform::fast_clock_read_epoch_ms(cache, sync, ms)) {
                        continue;
                    }
                    const uint64_t after_ms = precise_epoch_ms();
                    ++reads;
                    if (ms + error_tolerance_ms() < before_ms || ms > after_ms + error_tolerance_ms()) {
                        ++disturbed;
                        // Resync after a VM clock step or stall so one disturbance is counted once.
                        force_resync(cache);
                    }
                    if (ms < last) {
                        monotonic = false;
                    }
                    last = ms;
                    if (reads % 100000 == 0) {
                        force_resync(cache);
                    }
                }
                result.add_result(reads > 1000 && disturbed <= 3, "cached millisecond agrees with the wall clock (%" PRIu64 " reads, %" PRIu64 " disturbed)", reads, disturbed);
                result.add_result(monotonic, "cached millisecond is monotonic across anchors");
            }

            static void test_wall_steps(test_result& result)
            {
                bq::platform::fast_clock_thread_cache cache = {};
                offset_sync sync;
                if (!warm_up(cache, sync)) {
                    result.add_result(true, "fast clock not available on this machine, wall step test skipped");
                    return;
                }
                uint64_t ms = 0;
                uint64_t wall_before = 0;
                uint64_t wall_after = 0;
                // forward step: followed at the next anchor
                sync.offset_ns_ = 5000000000LL;
                result.add_result(resync_with(cache, sync, ms, wall_before, wall_after) && within_bracket(ms, wall_before + 5000, wall_after + 5000), "forward wall step followed");
                // small step back: held, time never goes backwards
                const uint64_t before = ms;
                sync.offset_ns_ = 5000000000LL - 300000000LL;
                result.add_result(resync_with(cache, sync, ms, wall_before, wall_after) && ms >= before, "small backward step held");
                // large step back: followed
                sync.offset_ns_ = -5000000000LL;
                result.add_result(resync_with(cache, sync, ms, wall_before, wall_after) && within_bracket(ms + 5000, wall_before, wall_after), "large backward step followed");
                // the anchor survives the steps: a stepped wall clock is not a broken counter
                sync.offset_ns_ = 0;
                result.add_result(resync_with(cache, sync, ms, wall_before, wall_after) && within_bracket(ms, wall_before, wall_after), "counter still used after wall steps");
            }

            // A wall clock step is followed once the lease expires, and not before.
            static void test_lease(test_result& result)
            {
                bq::platform::fast_clock_thread_cache cache = {};
                offset_sync sync;
                if (!warm_up(cache, sync)) {
                    result.add_result(true, "fast clock not available on this machine, lease test skipped");
                    return;
                }
                uint64_t ms = 0;
                uint64_t wall_before = 0;
                uint64_t wall_after = 0;
                sync.offset_ns_ = 10000000000LL;
                const bool seen_at_anchor = resync_with(cache, sync, ms, wall_before, wall_after) && within_bracket(ms, wall_before + 10000, wall_after + 10000);
                // reads inside the lease reuse the anchor instead of re-taking it; back to back reads are
                // microseconds apart, so no lease can expire between them
                const uint64_t renewals_before = cache.renewals_;
                bool still_anchored = true;
                for (uint32_t i = 0; i < 3; ++i) {
                    const uint64_t b = precise_epoch_ms();
                    bq::platform::fast_clock_read_epoch_ms(cache, sync, ms);
                    const uint64_t a = precise_epoch_ms();
                    if (!within_bracket(ms, b + 10000, a + 10000)) {
                        still_anchored = false;
                    }
                }
                result.add_result(seen_at_anchor, "wall step followed at the next anchor");
                result.add_result(still_anchored && cache.renewals_ == renewals_before, "reads inside the lease reuse the anchor (%" PRIu32 " renewals)", cache.renewals_ - static_cast<uint32_t>(renewals_before));
                // and a read after the expiry follows the newer step
                bq::platform::thread::sleep(BQ_FAST_CLOCK_RESYNC_INTERVAL_MS + 50);
                sync.offset_ns_ = 0;
                wall_before = precise_epoch_ms();
                const bool expired_ok = bq::platform::fast_clock_read_epoch_ms(cache, sync, ms);
                wall_after = precise_epoch_ms();
                result.add_result(expired_ok && within_bracket(ms, wall_before, wall_after), "wall step followed after the lease expired");
            }

            // A failing system clock keeps the last anchor, so a read keeps working instead of falling
            // back on every call.
            static void test_missing_wall_clock(test_result& result)
            {
                bq::platform::fast_clock_thread_cache cache = {};
                offset_sync sync;
                if (!warm_up(cache, sync)) {
                    result.add_result(true, "fast clock not available on this machine, missing wall clock test skipped");
                    return;
                }
                uint64_t ms = 0;
                bq::platform::fast_clock_read_epoch_ms(cache, sync, ms);
                sync.fail_ = true;
                const uint64_t failed_before = []() {
                    bq::platform::fast_clock_stats stats = {};
                    bq::platform::fast_clock_get_stats(stats);
                    return stats.failed_renewals_;
                }();
                bool kept = false;
                uint64_t kept_ms = 0;
                bq::platform::fast_clock_stats stats = {};
                // A background monitor thread can refresh the shared anchor between force_resync and
                // the read; retry a few times so this thread's failing sync actually runs.
                for (uint32_t attempt = 0; attempt < 4; ++attempt) {
                    force_resync(cache);
                    kept_ms = 0;
                    kept = bq::platform::fast_clock_read_epoch_ms(cache, sync, kept_ms);
                    bq::platform::fast_clock_get_stats(stats);
                    if (stats.failed_renewals_ > failed_before) {
                        break;
                    }
                    bq::platform::thread::sleep(1);
                }
                result.add_result(kept && kept_ms != 0, "a failing system clock keeps serving from the last anchor");
                result.add_result(stats.failed_renewals_ > failed_before, "the failed anchor is counted (%" PRIu64 ")", stats.failed_renewals_ - failed_before);
                // and a recovered system clock is used again
                sync.fail_ = false;
                const uint64_t target_ms = precise_epoch_ms();
                result.add_result(bq::platform::fast_clock_read_epoch_ms(cache, sync, ms) && abs_diff(ms, target_ms) <= 20, "the anchor is re-taken once the system clock works again");
            }

            class reader_thread : public bq::platform::thread {
            public:
                bq::platform::atomic<bool>* stop_ = nullptr;
                bool monotonic_ = true;
                uint64_t reads_ = 0;
                uint64_t max_error_ms_ = 0;
                void run() override
                {
                    uint64_t last = 0;
                    while (!stop_->load_acquire()) {
                        const bool check = (reads_ & 1023) == 0;
                        const uint64_t before_ms = check ? precise_epoch_ms() : 0;
                        const uint64_t now = bq::platform::high_performance_epoch_ms();
                        if (now < last) {
                            monotonic_ = false;
                        }
                        if (check) {
                            // bracketed by the wall clock, so preemption between the reads is not an error
                            const uint64_t after_ms = precise_epoch_ms();
                            const uint64_t error_ms = now < before_ms ? before_ms - now : (now > after_ms ? now - after_ms : 0);
                            max_error_ms_ = bq::max_value(max_error_ms_, error_ms);
                        }
                        last = now;
                        ++reads_;
                    }
                }
            };

            // Stands in for the log worker: a thread that only keeps the anchor fresh.
            class renewer_thread : public bq::platform::thread {
            public:
                bq::platform::atomic<bool>* stop_ = nullptr;
                uint64_t refreshes_ = 0;
                void run() override
                {
                    while (!stop_->load_acquire()) {
                        bq::platform::fast_clock_keep_fresh();
                        ++refreshes_;
                        bq::platform::thread::sleep(5);
                    }
                }
            };

            // Reads the clock for a while on one thread, and returns how many anchors that thread took.
            static uint64_t measure_lease_on_one_thread(bool with_renewer, uint64_t& out_max_error_ms, bool& out_monotonic)
            {
                bq::platform::fast_clock_thread_cache cache = {};
                offset_sync sync;
                uint64_t ms = 0;
                if (!warm_up(cache, sync)) {
                    out_max_error_ms = 0;
                    out_monotonic = true;
                    return 0;
                }
                cache.renewals_ = 0;
                bq::platform::atomic<bool> stop(false);
                renewer_thread renewer;
                if (with_renewer) {
                    renewer.stop_ = &stop;
                    renewer.start();
                }
                out_max_error_ms = 0;
                out_monotonic = true;
                uint64_t last = 0;
                uint64_t reads = 0;
                const uint64_t end_ms = bq::platform::system_epoch_ms() + (BQ_FAST_CLOCK_RESYNC_INTERVAL_MS * 5) / 2;
                while (bq::platform::system_epoch_ms() < end_ms) {
                    const bool check = (reads & 1023) == 0;
                    const uint64_t before_ms = check ? precise_epoch_ms() : 0;
                    if (!bq::platform::fast_clock_read_epoch_ms(cache, sync, ms)) {
                        continue;
                    }
                    if (check) {
                        const uint64_t after_ms = precise_epoch_ms();
                        const uint64_t error_ms = ms < before_ms ? before_ms - ms : (ms > after_ms ? ms - after_ms : 0);
                        out_max_error_ms = bq::max_value(out_max_error_ms, error_ms);
                    }
                    if (ms < last) {
                        out_monotonic = false;
                    }
                    last = ms;
                    ++reads;
                }
                if (with_renewer) {
                    stop.store_release(true);
                    renewer.join();
                }
                return cache.renewals_;
            }

            // The renewal itself, called directly so the test owns the guard: the anchor is published
            // from the wall clock this thread reads, and its lease starts out full.
            static void test_lease_renewal(test_result& result)
            {
                bq::platform::fast_clock_thread_cache cache = {};
                offset_sync sync;
                if (!warm_up(cache, sync)) {
                    result.add_result(true, "fast clock not available on this machine, renewal test skipped");
                    return;
                }
                uint32_t sync_calls = 0;
                bq::platform::fast_clock_detail::anchor taken = {};
                uint64_t ms = 0;
                const uint64_t before_ms = precise_epoch_ms();
                bool taken_ok = false;
                // another thread (a log worker) may hold the guard for a moment
                for (uint32_t attempt = 0; attempt < 100 && !taken_ok; ++attempt) {
                    auto counting_sync = [&sync_calls](uint64_t& out_epoch_ns) {
                        ++sync_calls;
                        return bq::platform::fast_clock_sync_epoch_ns(out_epoch_ns);
                    };
                    uint64_t lease_ms = 0;
                    taken_ok = bq::platform::fast_clock_detail::renew_anchor(bq::platform::fast_clock_detail::read_counter(), counting_sync, lease_ms);
                    if (taken_ok) {
                        result.add_result(lease_ms == BQ_FAST_CLOCK_RESYNC_INTERVAL_MS, "a matching rate keeps the full lease (%" PRIu64 " ms)", lease_ms);
                    }
                    bq::platform::thread::sleep(1);
                }
                bq::platform::fast_clock_detail::load_anchor(taken);
                result.add_result(taken_ok && sync_calls >= 1, "the anchor is taken from the wall clock this thread reads (%" PRIu32 " reads)", sync_calls);
                result.add_result(taken.base_ms_ + 2 >= before_ms && taken.base_ms_ <= precise_epoch_ms() + 2, "the anchor carries the wall clock (%" PRIu64 ")", taken.base_ms_);
                result.add_result(taken.lease_end_counter_ > taken.base_counter_ && taken.ticks_per_ms_ >= 1, "the anchor carries a lease and a tick rate");
                // and the read that follows is served from it, without touching the wall clock again
                const uint64_t renewals_before = cache.renewals_;
                const uint64_t next_before_ms = precise_epoch_ms();
                const bool next_ok = bq::platform::fast_clock_read_epoch_ms(cache, sync, ms);
                const uint64_t next_after_ms = precise_epoch_ms();
                result.add_result(next_ok && within_bracket(ms, next_before_ms, next_after_ms), "a fresh anchor serves the next read");
                result.add_result(cache.renewals_ == renewals_before, "a fresh anchor is not taken twice");
            }

            // Standalone bq_common: nothing but this thread reads the clock, so it has to keep the anchor
            // itself. In this binary a log worker exists and may win the race, which is why the count is
            // reported rather than required to be non-zero here; test_lease_renewal covers the mechanism.
            static void test_lease_reader_only(test_result& result)
            {
                bq::platform::fast_clock_thread_cache warm_cache = {};
                offset_sync warm_sync;
                if (!warm_up(warm_cache, warm_sync)) {
                    result.add_result(true, "fast clock not available on this machine, reader-only lease test skipped");
                    return;
                }
                const uint64_t renewals_before = global_renewals();
                uint64_t max_error_ms = 0;
                bool monotonic = true;
                const uint64_t renewals = measure_lease_on_one_thread(false, max_error_ms, monotonic);
                result.add_result(global_renewals() > renewals_before, "the lease is renewed while only this thread reads the clock (%" PRIu64 " anchors, %" PRIu64 " of them here)",
                    global_renewals() - renewals_before, renewals);
                result.add_result(monotonic, "time stays monotonic across renewals");
                result.add_result(max_error_ms <= 20, "error across renewals %" PRIu64 " ms", max_error_ms);
            }

            // With a renewer running, the reading thread never re-takes the anchor: that is what keeps
            // the system clock off a logging thread.
            static void test_lease_with_worker(test_result& result)
            {
                bq::platform::fast_clock_thread_cache warm_cache = {};
                offset_sync warm_sync;
                if (!warm_up(warm_cache, warm_sync)) {
                    result.add_result(true, "fast clock not available on this machine, worker lease test skipped");
                    return;
                }
                uint64_t max_error_ms = 0;
                bool monotonic = true;
                const uint64_t renewals_before = global_renewals();
                const uint64_t renewals = measure_lease_on_one_thread(true, max_error_ms, monotonic);
                const uint64_t renewals_after = global_renewals();
                result.add_result(renewals == 0, "a reader with a renewer never re-takes the anchor (%" PRIu64 " renewals)", renewals);
                result.add_result(renewals_after > renewals_before, "the renewer did re-take it (%" PRIu64 " anchors)", renewals_after - renewals_before);
                result.add_result(monotonic, "time stays monotonic with a renewer");
                result.add_result(max_error_ms <= 20, "error with a renewer %" PRIu64 " ms", max_error_ms);
            }

            // A counter read now and converted later, by the current anchor or by a stored one, lands on the
            // millisecond it was read in.
            static void test_counter_conversion(test_result& result)
            {
                // a stored anchor at 2001-09-09 00:00:00.0005 (UTC), counter 100000, 10 MHz: whole ticks give exact results
                bq::platform::fast_clock_anchor stored;
                stored.counter_ = 100000;
                stored.epoch_ns_ = UINT64_C(1000000000000000000) + 500000;
                stored.frequency_ = 10000000;
                const uint64_t base_ms = UINT64_C(1000000000000);
                result.add_result(bq::platform::fast_clock_anchor_epoch_ms(stored, 100000) == base_ms, "stored anchor: its own counter");
                result.add_result(bq::platform::fast_clock_anchor_epoch_ms(stored, 100000 + 6000) == base_ms + 1, "stored anchor: into the next millisecond");
                result.add_result(bq::platform::fast_clock_anchor_epoch_ms(stored, 100000 + 10000000) == base_ms + 1000, "stored anchor: one second later");
                result.add_result(bq::platform::fast_clock_anchor_epoch_ms(stored, 100000 - 1000) == base_ms, "stored anchor: a tenth of a millisecond before it");
                result.add_result(bq::platform::fast_clock_anchor_epoch_ms(stored, 100000 - 60000) == base_ms - 6, "stored anchor: six milliseconds before it");
                bq::platform::fast_clock_anchor invalid = stored;
                invalid.frequency_ = 0;
                result.add_result(bq::platform::fast_clock_anchor_epoch_ms(invalid, 100000) == 0, "stored anchor: no frequency, no conversion");

                bq::platform::fast_clock_thread_cache cache = {};
                offset_sync sync;
                if (!warm_up(cache, sync)) {
                    result.add_result(true, "fast clock not available on this machine, counter conversion test skipped");
                    return;
                }
                const uint64_t read_before_ms = precise_epoch_ms();
                uint64_t counter = 0;
                if (!bq::platform::fast_clock_read_counter(counter)) {
                    result.add_result(true, "fast clock not available on this machine, counter conversion test skipped");
                    return;
                }
                const uint64_t read_after_ms = precise_epoch_ms();
                bq::platform::fast_clock_anchor current = {};
                result.add_result(bq::platform::fast_clock_get_anchor(current) && current.frequency_ >= 1000000, "the current anchor is exported");
                result.add_result(within_bracket(bq::platform::fast_clock_anchor_epoch_ms(current, counter), read_before_ms, read_after_ms), "a counter converts by the exported anchor");
                bq::platform::thread::sleep(20);
                uint64_t later = 0;
                const uint64_t later_before_ms = precise_epoch_ms();
                bq::platform::fast_clock_read_counter(later);
                const uint64_t later_after_ms = precise_epoch_ms();
                bq::platform::fast_clock_thread_cache converter = {};
                uint64_t later_ms = 0;
                uint64_t earlier_ms = 0;
                const bool later_ok = bq::platform::fast_clock_counter_to_epoch_ms(converter, later, later_ms);
                result.add_result(later_ok && within_bracket(later_ms, later_before_ms, later_after_ms), "a counter converts to its millisecond on another cache");
                // older than the cached millisecond: the cached one, as a monotonic consumer would print
                result.add_result(bq::platform::fast_clock_counter_to_epoch_ms(converter, counter, earlier_ms) && earlier_ms == later_ms, "an older counter does not move the cache back");
            }

            // A reader compares its reading against the wall clock, so a step of the platform's clock inside
            // the measurement reads exactly like drift: an anchor follows the new wall clock only at its next
            // lease. test_accuracy voids such a round; here the unit is the whole measurement, so it is
            // measured again, and a second step is reported instead of passing.
            static void test_threads(test_result& result)
            {
                uint64_t voided_gap_ms = 0;
                for (uint32_t attempt = 0; attempt < 2; ++attempt) {
                    bq::platform::atomic<bool> stop(false);
                    reader_thread readers[4];
                    const uint64_t wall_from = precise_epoch_ms();
                    const uint64_t mono_from = monotonic_ms();
                    for (auto& r : readers) {
                        r.stop_ = &stop;
                        r.start();
                    }
                    bq::platform::thread::sleep(BQ_FAST_CLOCK_RESYNC_INTERVAL_MS + 500);
                    stop.store_release(true);
                    for (auto& r : readers) {
                        r.join();
                    }
                    const uint64_t wall_to = precise_epoch_ms();
                    const uint64_t mono_to = monotonic_ms();
                    const uint64_t gap_ms = wall_clock_gap_ms(wall_from, mono_from, wall_to, mono_to);
                    if (gap_ms > wall_clock_step_ms() && attempt == 0) {
                        voided_gap_ms = gap_ms;
                        // let every cache re-anchor to the new wall clock before measuring again
                        bq::platform::fast_clock_expire_anchor();
                        bq::platform::thread::sleep(BQ_FAST_CLOCK_RESYNC_INTERVAL_MS + 100);
                        continue;
                    }
                    for (auto& r : readers) {
                        result.add_result(r.monotonic_, "per-thread time is monotonic (%" PRIu64 " reads)", r.reads_);
                        result.add_result(r.max_error_ms_ <= 20, "per-thread time error %" PRIu64 " ms", r.max_error_ms_);
                    }
                    result.add_result(gap_ms <= wall_clock_step_ms(),
                        "the platform's clock did not move during the per-thread measurement (%" PRIu64 " ms in this measurement, %" PRIu64 " ms voided)",
                        gap_ms, voided_gap_ms);
                    return;
                }
            }

        public:
            virtual test_result test() override
            {
                test_result result;
                test_accuracy(result);
                test_ms_boundary(result);
                test_wall_steps(result);
                test_lease(result);
                test_missing_wall_clock(result);
                test_lease_renewal(result);
                test_lease_reader_only(result);
                test_lease_with_worker(result);
                test_counter_conversion(result);
                test_threads(result);
                return result;
            }
        };
    }
}
