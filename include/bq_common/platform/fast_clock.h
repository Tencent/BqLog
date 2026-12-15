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
// Hardware counter clock. The counter is anchored to the wall clock once per lease and published as
// one snapshot; a read then only multiplies and adds, and never calls into the system clock. The
// lease is re-taken by whoever finds it expired, or by the log worker, so a process that logs does
// not read the system clock on its logging threads at all.
#include "bq_common/bq_common_public_include.h"
#include "bq_common/platform/atomic/atomic.h"
#if defined(BQ_MSVC) && !defined(BQ_MODULE_SYSTEM_HEADERS_PREINCLUDED)
#include <intrin.h>
#endif
#if defined(BQ_IOS) && !defined(BQ_MODULE_SYSTEM_HEADERS_PREINCLUDED)
#include <mach/mach_time.h>
#endif
#if defined(BQ_MSVC) && defined(BQ_ARM_64)
// ARM64_SYSREG encodings from winnt.h, without including windows.h
#define BQ_ARM64_SYSREG_CNTVCT 0x5F02
#define BQ_ARM64_SYSREG_CNTFRQ 0x5F00
#endif

// The lease of one anchor, in milliseconds: how long the wall clock read behind it is allowed to be.
// A wall clock correction is followed within this period. Must be the same in every translation unit
// of a module.
#ifndef BQ_FAST_CLOCK_RESYNC_INTERVAL_MS
#define BQ_FAST_CLOCK_RESYNC_INTERVAL_MS 1000
#endif

#if (defined(BQ_ARM_64) || defined(BQ_X86_64)) && BQ_HAS_USER_COUNTER
#define BQ_FAST_CLOCK_SUPPORTED 1
#endif

namespace bq {
    BQ_MODULE_EXPORT_BEGIN
    namespace platform {
        // Per-thread state. Zero initialized. A read touches the two counters only; everything else
        // lives in the shared anchor, so a thread that logs pays no more than before.
        struct fast_clock_thread_cache {
            uint64_t next_ms_counter_; // recompute the millisecond once the counter reaches this
            uint64_t epoch_ms_; // last millisecond handed out; the next one never goes below it
            // This thread's copy of the anchor: a millisecond boundary is computed from the thread's own
            // memory, and the shared anchor is read once per lease.
            uint64_t base_counter_;
            uint64_t base_ms_;
            uint64_t base_ms_fraction_;
            uint64_t ms_mul_; // 0 until the thread has adopted an anchor
            uint64_t ticks_per_ms_;
            uint64_t lease_end_counter_;
            uint32_t renewals_; // how often this thread re-took the shared anchor (diagnostics)
            uint32_t reserved_;
        };

        // The clock as a whole, for tests and for support.
        struct fast_clock_stats {
            uint64_t renewals_; // anchors taken
            uint64_t failed_renewals_; // times an anchor could not be taken
            uint64_t unavailable_reads_; // reads answered by the caller's fallback
            uint64_t rate_mismatches_; // anchors whose rate disagreed with the previous one
        };

        namespace fast_clock_detail {
            constexpr uint64_t ns_per_ms() { return 1000000ULL; }
            constexpr uint64_t ns_per_second() { return 1000000000ULL; }
            constexpr uint64_t max_backward_hold_ms() { return 1000; }
            constexpr uint64_t frequency_measure_window_ns() { return 20 * ns_per_ms(); }
            constexpr uint64_t frequency_settled_window_ns() { return 2000 * ns_per_ms(); }
            constexpr uint32_t max_sync_attempts() { return 4; }
            // A lease is shortened to this while the counter and the wall clock disagree, so a counter
            // that steps is corrected quickly; a wall clock step disagrees once and restores it.
            constexpr uint64_t unstable_lease_ms() { return 10; }
            // Startup: the frequency needs a window before it can be measured, and until then no anchor
            // can be published. Retries back off in counter ticks, so that window costs a few dozen
            // system clock reads instead of one per log call.
            constexpr uint64_t retry_ticks_first() { return 256ULL; }
            constexpr uint64_t retry_ticks_max() { return 1ULL << 18; }

            // The anchor, its lease, and the state of the one thread re-taking it.
            enum anchor_field {
                f_counter_frequency = 0, // ticks per second, 0 until measured
                f_base_counter, // counter at the anchor
                f_base_ms, // wall clock milliseconds at the anchor
                f_base_ms_fraction, // sub-millisecond part at the anchor, 2^-64 of a millisecond
                f_ms_mul, // milliseconds per tick, 2^-64 binary fraction
                f_ticks_per_ms, // counter ticks per millisecond
                f_lease_end_counter, // re-take the anchor once the counter reaches this
                f_count
            };

            struct anchor {
                uint64_t counter_frequency_;
                uint64_t base_counter_;
                uint64_t base_ms_;
                uint64_t base_ms_fraction_;
                uint64_t ms_mul_;
                uint64_t ticks_per_ms_;
                uint64_t lease_end_counter_;
            };

            template <typename T = void>
            struct anchor_state {
                static atomic_trivially_constructible<uint32_t> version_; // odd while publishing
                static atomic_trivially_constructible<uint64_t> field_[f_count];
                static atomic_trivially_constructible<uint32_t> guard_; // 1 while one thread re-takes it
                static atomic_trivially_constructible<uint64_t> retry_ticks_;
                static atomic_trivially_constructible<uint64_t> renewals_;
                static atomic_trivially_constructible<uint64_t> failed_renewals_;
                static atomic_trivially_constructible<uint64_t> unavailable_reads_;
                static atomic_trivially_constructible<uint64_t> rate_mismatches_;
            };
            template <typename T>
            atomic_trivially_constructible<uint32_t> anchor_state<T>::version_;
            template <typename T>
            atomic_trivially_constructible<uint64_t> anchor_state<T>::field_[f_count];
            template <typename T>
            atomic_trivially_constructible<uint32_t> anchor_state<T>::guard_;
            template <typename T>
            atomic_trivially_constructible<uint64_t> anchor_state<T>::retry_ticks_;
            template <typename T>
            atomic_trivially_constructible<uint64_t> anchor_state<T>::renewals_;
            template <typename T>
            atomic_trivially_constructible<uint64_t> anchor_state<T>::failed_renewals_;
            template <typename T>
            atomic_trivially_constructible<uint64_t> anchor_state<T>::unavailable_reads_;
            template <typename T>
            atomic_trivially_constructible<uint64_t> anchor_state<T>::rate_mismatches_;

            // Inputs of the frequency measurement, written only under the guard.
            template <typename T = void>
            struct frequency_state {
                static atomic_trivially_constructible<uint64_t> measured_;
                static atomic_trivially_constructible<uint64_t> measure_counter_;
                static atomic_trivially_constructible<uint64_t> measure_wall_ns_;
            };
            template <typename T>
            atomic_trivially_constructible<uint64_t> frequency_state<T>::measured_;
            template <typename T>
            atomic_trivially_constructible<uint64_t> frequency_state<T>::measure_counter_;
            template <typename T>
            atomic_trivially_constructible<uint64_t> frequency_state<T>::measure_wall_ns_;

            bq_forceinline void count(atomic_trivially_constructible<uint64_t>& counter)
            {
                counter.store_relaxed(counter.load_relaxed() + 1);
            }

            bq_forceinline uint64_t read_counter()
            {
#if defined(BQ_IOS)
                // Apple guarantees mach_absolute_time, not EL0 access to CNTVCT_EL0: some iOS versions on
                // older devices trap the MRS below and raise SIGILL, which kills the process on the first
                // log call (an A9 based iPhone 6s Plus on iOS 15.8 did; newer devices did not). On arm64 the
                // timebase keeps the same 24 MHz tick, so the counter semantics are unchanged.
                // TODO: probe the MRS once at initialization (sigaction + sigsetjmp) and keep the inline
                // read where the kernel allows it; a call costs about 4 ns, which is the p50 of a log call.
                return static_cast<uint64_t>(mach_absolute_time());
#elif defined(BQ_ARM_64) && (defined(BQ_GCC) || defined(BQ_CLANG))
                uint64_t value;
                __asm__ volatile("mrs %0, cntvct_el0" : "=r"(value));
                return value;
#elif defined(BQ_ARM_64) && defined(BQ_MSVC)
                return static_cast<uint64_t>(_ReadStatusReg(BQ_ARM64_SYSREG_CNTVCT));
#elif defined(BQ_X86_64) && defined(BQ_MSVC)
                return __rdtsc();
#elif defined(BQ_X86_64)
                return __builtin_ia32_rdtsc();
#else
                return 0;
#endif
            }

            // x86 has no portable TSC frequency: measured from the first anchor, refined until the span
            // reaches 2 s. arm64 reads it from a register. Called only under the guard.
            inline uint64_t counter_frequency(uint64_t counter, uint64_t wall_ns, bool& out_settled)
            {
                typedef frequency_state<> s;
                uint64_t frequency = anchor_state<>::field_[f_counter_frequency].load_relaxed();
                if (frequency == 0) {
                    frequency = s::measured_.load_relaxed();
                }
                out_settled = true;
#if defined(BQ_ARM_64) || defined(BQ_IOS)
                if (frequency) {
                    return frequency;
                }
#if defined(BQ_IOS)
                // Same reasoning as read_counter: CNTFRQ_EL0 is the companion of CNTVCT_EL0 and is not
                // documented for EL0 either, so the frequency is derived from the timebase instead
                // (ns = ticks * numer / denom, hence ticks per second = 1e9 * denom / numer).
                mach_timebase_info_data_t timebase;
                if (mach_timebase_info(&timebase) != 0 || timebase.numer == 0 || timebase.denom == 0) {
                    return 0; // the caller falls back to the system clock
                }
                frequency = static_cast<uint64_t>(static_cast<double>(ns_per_second()) * static_cast<double>(timebase.denom) / static_cast<double>(timebase.numer));
#elif defined(BQ_GCC) || defined(BQ_CLANG)
                __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
#elif defined(BQ_MSVC)
                frequency = static_cast<uint64_t>(_ReadStatusReg(BQ_ARM64_SYSREG_CNTFRQ));
#endif
                (void)counter;
                (void)wall_ns;
#else
                const uint64_t measure_wall_ns = s::measure_wall_ns_.load_relaxed();
                if (measure_wall_ns == 0) {
                    uint64_t expected = 0;
                    if (s::measure_counter_.compare_exchange_strong(expected, counter, memory_order::relaxed, memory_order::relaxed)) {
                        s::measure_wall_ns_.store_relaxed(wall_ns);
                    }
                    return 0;
                }
                if (frequency && wall_ns >= measure_wall_ns + frequency_settled_window_ns()) {
                    return frequency;
                }
                out_settled = false;
                const uint64_t measure_counter = s::measure_counter_.load_relaxed();
                if (wall_ns < measure_wall_ns + frequency_measure_window_ns() || counter <= measure_counter) {
                    return frequency;
                }
                frequency = static_cast<uint64_t>(static_cast<double>(counter - measure_counter) * static_cast<double>(ns_per_second()) / static_cast<double>(wall_ns - measure_wall_ns));
#endif
                s::measured_.store_relaxed(frequency);
                return frequency;
            }

            // A reader never waits for a publisher: it retries once, then reports failure and the caller
            // keeps the millisecond it already had.
            inline bool load_anchor(anchor& out)
            {
                for (uint32_t attempt = 0; attempt < 2; ++attempt) {
                    const uint32_t before = anchor_state<>::version_.load_acquire();
                    if ((before & 1U) != 0U) {
                        continue;
                    }
                    uint64_t value[f_count];
                    for (uint32_t i = 0; i < static_cast<uint32_t>(f_count); ++i) {
                        value[i] = anchor_state<>::field_[i].load_relaxed();
                    }
                    if (anchor_state<>::version_.load_acquire() != before) {
                        continue;
                    }
                    out.counter_frequency_ = value[f_counter_frequency];
                    out.base_counter_ = value[f_base_counter];
                    out.base_ms_ = value[f_base_ms];
                    out.base_ms_fraction_ = value[f_base_ms_fraction];
                    out.ms_mul_ = value[f_ms_mul];
                    out.ticks_per_ms_ = value[f_ticks_per_ms];
                    out.lease_end_counter_ = value[f_lease_end_counter];
                    return true;
                }
                return false;
            }

            inline void publish_anchor(const anchor& in)
            {
                const uint32_t version = anchor_state<>::version_.load_relaxed();
                anchor_state<>::version_.store_release(version + 1U);
                anchor_state<>::field_[f_counter_frequency].store_relaxed(in.counter_frequency_);
                anchor_state<>::field_[f_base_counter].store_relaxed(in.base_counter_);
                anchor_state<>::field_[f_base_ms].store_relaxed(in.base_ms_);
                anchor_state<>::field_[f_base_ms_fraction].store_relaxed(in.base_ms_fraction_);
                anchor_state<>::field_[f_ms_mul].store_relaxed(in.ms_mul_);
                anchor_state<>::field_[f_ticks_per_ms].store_relaxed(in.ticks_per_ms_);
                anchor_state<>::field_[f_lease_end_counter].store_relaxed(in.lease_end_counter_);
                anchor_state<>::version_.store_release(version + 2U);
            }

            inline uint64_t ms_fraction(uint64_t ns)
            {
                return static_cast<uint64_t>(static_cast<double>(ns) * (18446744073709551616.0 / static_cast<double>(ns_per_ms())));
            }

            // Takes an anchor from the wall clock. Returns false when the counter is not usable yet or
            // another thread is already taking one; both leave the current anchor in place.
            template <typename SYNC>
            inline bool renew_anchor(uint64_t counter, const SYNC& sync, uint64_t& out_lease_ms)
            {
                uint32_t expected = 0;
                if (!anchor_state<>::guard_.compare_exchange_strong(expected, 1U, memory_order::acquire, memory_order::relaxed)) {
                    return false;
                }
                anchor previous = {};
                const bool have_previous = load_anchor(previous);
                // A preemption inside the bracket dates the anchor by half of it, so the tightest of a few
                // attempts is kept. One bracket wider than a millisecond is worse than the anchor already in
                // use: it would introduce more error than the drift of the old one.
                const uint64_t good_width = previous.counter_frequency_ ? previous.counter_frequency_ / 20000 : 0; // 50 us
                uint64_t best_width = UINT64_MAX;
                uint64_t at = 0;
                uint64_t wall_ns = 0;
                for (uint32_t attempt = 0; attempt < max_sync_attempts() && best_width > good_width; ++attempt) {
                    const uint64_t before = read_counter();
                    uint64_t attempt_wall_ns = 0;
                    if (!sync(attempt_wall_ns)) {
                        break;
                    }
                    const uint64_t width = read_counter() - before;
                    if (width < best_width) {
                        best_width = width;
                        at = before + (width >> 1);
                        wall_ns = attempt_wall_ns;
                    }
                }
                bool published = false;
                if (best_width != UINT64_MAX) {
                    bool frequency_settled = true;
                    const uint64_t frequency = counter_frequency(at, wall_ns, frequency_settled);
                    const uint64_t max_width = frequency ? frequency / 1000ULL : 0;
                    if (frequency >= 1000000ULL && best_width <= max_width) {
                        anchor next;
                        next.counter_frequency_ = frequency;
                        next.base_counter_ = at;
                        next.base_ms_ = wall_ns / ns_per_ms();
                        next.base_ms_fraction_ = ms_fraction(wall_ns % ns_per_ms());
                        next.ms_mul_ = static_cast<uint64_t>(18446744073709551616.0 * 1000.0 / static_cast<double>(frequency));
                        next.ticks_per_ms_ = frequency / 1000ULL;
                        if (next.ticks_per_ms_ == 0) {
                            next.ticks_per_ms_ = 1;
                        }
                        uint64_t lease_ms = BQ_FAST_CLOCK_RESYNC_INTERVAL_MS;
                        if (have_previous && previous.counter_frequency_ != 0 && next.base_counter_ > previous.base_counter_
                            && next.base_ms_ >= previous.base_ms_) {
                            uint64_t expected_ms = 0;
                            bq::bq_umul128(next.base_counter_ - previous.base_counter_, previous.ms_mul_, expected_ms);
                            const uint64_t actual_ms = next.base_ms_ - previous.base_ms_;
                            const uint64_t tolerance = expected_ms / 100 + 1; // 1%, plus the rounding of both anchors
                            if (actual_ms > expected_ms + tolerance || expected_ms > actual_ms + tolerance) {
                                count(anchor_state<>::rate_mismatches_);
                                lease_ms = unstable_lease_ms();
                            }
                        }
                        next.lease_end_counter_ = at + frequency * lease_ms / 1000ULL;
                        publish_anchor(next);
                        anchor_state<>::retry_ticks_.store_relaxed(0);
                        count(anchor_state<>::renewals_);
                        out_lease_ms = lease_ms;
                        published = true;
                    }
                }
                if (!published) {
                    // Back off in counter ticks, and keep the current anchor with the lease already expired
                    // so that the next read retries after the backoff rather than immediately.
                    uint64_t retry = anchor_state<>::retry_ticks_.load_relaxed();
                    retry = retry ? retry * 2 : retry_ticks_first();
                    if (retry > retry_ticks_max()) {
                        retry = retry_ticks_max();
                    }
                    anchor_state<>::retry_ticks_.store_relaxed(retry);
                    if (have_previous) {
                        anchor keep = previous;
                        keep.lease_end_counter_ = (counter > keep.base_counter_ ? counter : keep.base_counter_) + retry;
                        publish_anchor(keep);
                    }
                    count(anchor_state<>::failed_renewals_);
                }
                anchor_state<>::guard_.store_release(0);
                return published;
            }

            // Copies the shared anchor into the thread's cache, re-taking it first when its lease ended.
            // False when there is no anchor at all yet.
            template <typename SYNC>
            inline bool adopt_anchor(fast_clock_thread_cache& cache, uint64_t counter, const SYNC& sync)
            {
                anchor current;
                bool usable = load_anchor(current) && current.counter_frequency_ != 0;
                if (!usable || counter >= current.lease_end_counter_) {
                    uint64_t lease_ms = 0;
                    if (renew_anchor(counter, sync, lease_ms)) {
                        ++cache.renewals_;
                        usable = load_anchor(current) && current.counter_frequency_ != 0;
                    }
                }
                if (!usable) {
                    return false;
                }
                cache.base_counter_ = current.base_counter_;
                cache.base_ms_ = current.base_ms_;
                cache.base_ms_fraction_ = current.base_ms_fraction_;
                cache.ms_mul_ = current.ms_mul_;
                cache.ticks_per_ms_ = current.ticks_per_ms_;
                cache.lease_end_counter_ = current.lease_end_counter_;
                return true;
            }

            // Moves the thread's cache to the millisecond of counter and returns it, or 0 when there is no
            // usable anchor yet and the caller has to fall back to the system clock. Shared memory is read
            // only when the thread's copy of the anchor reached the end of its lease.
            template <typename SYNC>
            inline uint64_t advance(fast_clock_thread_cache& cache, uint64_t counter, const SYNC& sync)
            {
                if (counter >= cache.lease_end_counter_) {
                    // a thread whose copy cannot be replaced keeps using it: the counter is still exact
                    if (!adopt_anchor(cache, counter, sync) && cache.ms_mul_ == 0) {
                        count(anchor_state<>::unavailable_reads_);
                        return 0;
                    }
                }
                // below the anchor: moved to a core whose counter is behind
                const uint64_t at = counter < cache.base_counter_ ? cache.base_counter_ : counter;
                uint64_t whole_ms = 0;
                const uint64_t fraction = bq::bq_umul128(at - cache.base_counter_, cache.ms_mul_, whole_ms);
                const uint64_t sum = fraction + cache.base_ms_fraction_;
                uint64_t epoch_ms = cache.base_ms_ + whole_ms + (sum < fraction ? 1ULL : 0ULL);
                if (epoch_ms < cache.epoch_ms_ && cache.epoch_ms_ - epoch_ms <= max_backward_hold_ms()) {
                    epoch_ms = cache.epoch_ms_;
                }
                cache.epoch_ms_ = epoch_ms;
                uint64_t next = 0;
                if (epoch_ms >= cache.base_ms_ && epoch_ms - cache.base_ms_ < 60000ULL) {
                    next = cache.base_counter_ + (epoch_ms - cache.base_ms_ + 1ULL) * cache.ticks_per_ms_;
                }
                if (next <= counter) {
                    next = counter + cache.ticks_per_ms_;
                }
                if (cache.lease_end_counter_ > counter && next > cache.lease_end_counter_) {
                    next = cache.lease_end_counter_;
                }
                cache.next_ms_counter_ = next;
                return epoch_ms;
            }
        }

        inline bool fast_clock_sync_epoch_ns(uint64_t& out_epoch_ns)
        {
#if defined(BQ_WIN)
            struct timespec ts;
            if (timespec_get(&ts, TIME_UTC) != TIME_UTC) {
                return false;
            }
#elif defined(BQ_POSIX)
            struct timespec ts;
            if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
                return false;
            }
#else
            (void)out_epoch_ns;
            return false;
#endif
#if defined(BQ_WIN) || defined(BQ_POSIX)
            out_epoch_ns = static_cast<uint64_t>(ts.tv_sec) * fast_clock_detail::ns_per_second() + static_cast<uint64_t>(ts.tv_nsec);
            return true;
#endif
        }

        // false: fall back to the system clock
        template <typename SYNC>
        bq_forceinline bool fast_clock_read_epoch_ms(fast_clock_thread_cache& cache, const SYNC& sync, uint64_t& out_epoch_ms)
        {
#if defined(BQ_FAST_CLOCK_SUPPORTED)
            const uint64_t counter = fast_clock_detail::read_counter();
            BQ_LIKELY_IF(counter < cache.next_ms_counter_)
            {
                out_epoch_ms = cache.epoch_ms_;
                return true;
            }
            out_epoch_ms = fast_clock_detail::advance(cache, counter, sync);
            return out_epoch_ms != 0;
#else
            (void)cache;
            (void)sync;
            (void)out_epoch_ms;
            return false;
#endif
        }

        bq_forceinline bool fast_clock_read_epoch_ms(fast_clock_thread_cache& cache, uint64_t& out_epoch_ms)
        {
            return fast_clock_read_epoch_ms(cache, fast_clock_sync_epoch_ns, out_epoch_ms);
        }

        // As above, and out_new_ms says whether this read stepped to a new millisecond, which a caller can
        // use to run checks once per millisecond instead of on every read.
        bq_forceinline bool fast_clock_read_epoch_ms(fast_clock_thread_cache& cache, uint64_t& out_epoch_ms, bool& out_new_ms)
        {
#if defined(BQ_FAST_CLOCK_SUPPORTED)
            const uint64_t counter = fast_clock_detail::read_counter();
            BQ_LIKELY_IF(counter < cache.next_ms_counter_)
            {
                out_new_ms = false;
                out_epoch_ms = cache.epoch_ms_;
                return true;
            }
            out_new_ms = true;
            out_epoch_ms = fast_clock_detail::advance(cache, counter, fast_clock_sync_epoch_ns);
            return out_epoch_ms != 0;
#else
            out_new_ms = true;
            (void)cache;
            (void)out_epoch_ms;
            return false;
#endif
        }

        // Keeps the anchor fresh for threads that read the clock rarely. The log worker calls this on
        // every wake-up, which is what keeps the system clock off the logging threads.
        inline void fast_clock_keep_fresh()
        {
#if defined(BQ_FAST_CLOCK_SUPPORTED)
            fast_clock_detail::anchor current;
            if (!fast_clock_detail::load_anchor(current)) {
                return;
            }
            const uint64_t counter = fast_clock_detail::read_counter();
            // Refresh at the half way point: a renewer that ran at the lease period itself would always
            // lose the race with the readers, which is the whole cost this avoids.
            if (current.lease_end_counter_ > current.base_counter_) {
                if (counter < current.base_counter_ + (current.lease_end_counter_ - current.base_counter_) / 2) {
                    return;
                }
            }
            uint64_t lease_ms = 0;
            fast_clock_detail::renew_anchor(counter, fast_clock_sync_epoch_ns, lease_ms);
#endif
        }

        // Expires the lease so that the next read re-takes the anchor. For tests.
        inline void fast_clock_expire_anchor()
        {
            fast_clock_detail::anchor current;
            if (fast_clock_detail::load_anchor(current)) {
                current.lease_end_counter_ = 0;
                fast_clock_detail::publish_anchor(current);
            }
        }

        inline void fast_clock_get_stats(fast_clock_stats& out_stats)
        {
            out_stats.renewals_ = fast_clock_detail::anchor_state<>::renewals_.load_relaxed();
            out_stats.failed_renewals_ = fast_clock_detail::anchor_state<>::failed_renewals_.load_relaxed();
            out_stats.unavailable_reads_ = fast_clock_detail::anchor_state<>::unavailable_reads_.load_relaxed();
            out_stats.rate_mismatches_ = fast_clock_detail::anchor_state<>::rate_mismatches_.load_relaxed();
        }
    }
    BQ_MODULE_EXPORT_END
}