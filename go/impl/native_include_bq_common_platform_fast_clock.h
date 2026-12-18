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
// Hardware counter clock. The counter is anchored to the wall clock once per lease and the anchor is
// published as one snapshot, so a read only multiplies and adds.
#include "native_include_bq_common_bq_common_public_include.h"
#include "native_include_bq_common_platform_atomic_atomic.h"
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

// The lease of one anchor in milliseconds: a wall clock correction is followed within this period.
// Must be the same in every translation unit of a module.
#ifndef BQ_FAST_CLOCK_RESYNC_INTERVAL_MS
#define BQ_FAST_CLOCK_RESYNC_INTERVAL_MS 1000
#endif

#if (defined(BQ_ARM_64) || defined(BQ_X86_64)) && BQ_HAS_USER_COUNTER
#define BQ_FAST_CLOCK_SUPPORTED 1
#endif

namespace bq {
    BQ_MODULE_EXPORT_BEGIN
    namespace platform {
        namespace fast_clock_detail {
            // The counter's mapping to the wall clock. ms_mul_ and base_ms_fraction_ are 2^-64 fractions of a
            // millisecond. Only uint64_t fields: it is copied to and from the published snapshot as an array.
            struct anchor {
                uint64_t counter_frequency_; // ticks per second, 0 until measured; must stay the first field
                uint64_t base_counter_;
                uint64_t base_ms_;
                uint64_t base_ms_fraction_;
                uint64_t ms_mul_;
                uint64_t ticks_per_ms_;
                uint64_t lease_end_counter_; // re-take the anchor once the counter reaches this
            };
        }

        // Per-thread state, zero initialized. A read touches the first two fields; the copy of the anchor is
        // read once per millisecond and replaced once per lease.
        struct fast_clock_thread_cache {
            uint64_t next_ms_counter_; // recompute the millisecond once the counter reaches this
            uint64_t epoch_ms_; // last millisecond handed out; the next one never goes below it
            fast_clock_detail::anchor anchor_; // ms_mul_ is 0 until the thread has a copy
            uint32_t renewals_; // anchors this thread took itself (diagnostics)
            uint32_t reserved_;
        };

        // An anchor in plain units, for a caller that stores it and converts counters later.
        struct fast_clock_anchor {
            uint64_t counter_;
            uint64_t epoch_ns_; // wall clock at counter_
            uint64_t frequency_; // counter ticks per second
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
            constexpr uint64_t min_frequency() { return 1000000ULL; }
            constexpr uint32_t max_sync_attempts() { return 4; }
            // A lease is shortened to this while the counter and the wall clock disagree, so a counter that
            // steps is corrected quickly; a wall clock step disagrees once and restores it.
            constexpr uint64_t unstable_lease_ms() { return 10; }
            // Until the frequency is measured no anchor can be published; retries back off in counter ticks.
            constexpr uint64_t retry_ticks_first() { return 256ULL; }
            constexpr uint64_t retry_ticks_max() { return 1ULL << 18; }
            constexpr uint32_t anchor_field_count() { return static_cast<uint32_t>(sizeof(anchor) / sizeof(uint64_t)); }
            static_assert(sizeof(anchor) == 7 * sizeof(uint64_t), "anchor must hold uint64_t fields only");

            // The published anchor (a seqlock), and the state of the one thread re-taking it.
            template <typename T = void>
            struct anchor_state {
                static atomic_trivially_constructible<uint32_t> version_; // odd while publishing
                static atomic_trivially_constructible<uint64_t> field_[anchor_field_count()];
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
            atomic_trivially_constructible<uint64_t> anchor_state<T>::field_[anchor_field_count()];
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
            inline uint64_t counter_frequency(uint64_t counter, uint64_t wall_ns)
            {
                typedef frequency_state<> s;
                uint64_t frequency = anchor_state<>::field_[0].load_relaxed(); // anchor::counter_frequency_
                if (frequency == 0) {
                    frequency = s::measured_.load_relaxed();
                }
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
            // keeps the anchor it already had.
            inline bool load_anchor(anchor& out)
            {
                for (uint32_t attempt = 0; attempt < 2; ++attempt) {
                    const uint32_t before = anchor_state<>::version_.load_acquire();
                    if ((before & 1U) != 0U) {
                        continue;
                    }
                    uint64_t value[anchor_field_count()];
                    for (uint32_t i = 0; i < anchor_field_count(); ++i) {
                        value[i] = anchor_state<>::field_[i].load_relaxed();
                    }
                    atomic_thread_fence_acquire(); // the fields are read before the version is checked again
                    if (anchor_state<>::version_.load_relaxed() != before) {
                        continue;
                    }
                    memcpy(&out, value, sizeof(out));
                    return true;
                }
                return false;
            }

            inline void publish_anchor(const anchor& in)
            {
                uint64_t value[anchor_field_count()];
                memcpy(value, &in, sizeof(in));
                const uint32_t version = anchor_state<>::version_.load_relaxed();
                anchor_state<>::version_.store_relaxed(version + 1U);
                atomic_thread_fence_release(); // a reader that sees a new field also sees the odd version
                for (uint32_t i = 0; i < anchor_field_count(); ++i) {
                    anchor_state<>::field_[i].store_relaxed(value[i]);
                }
                anchor_state<>::version_.store_release(version + 2U);
            }

            inline uint64_t ms_fraction(uint64_t ns)
            {
                return static_cast<uint64_t>(static_cast<double>(ns) * (18446744073709551616.0 / static_cast<double>(ns_per_ms())));
            }

            // frequency must be at least min_frequency(). The lease starts out expired.
            inline anchor make_anchor(uint64_t counter, uint64_t epoch_ns, uint64_t frequency)
            {
                anchor result;
                result.counter_frequency_ = frequency;
                result.base_counter_ = counter;
                result.base_ms_ = epoch_ns / ns_per_ms();
                result.base_ms_fraction_ = ms_fraction(epoch_ns % ns_per_ms());
                result.ms_mul_ = static_cast<uint64_t>(18446744073709551616.0 * 1000.0 / static_cast<double>(frequency));
                result.ticks_per_ms_ = frequency / 1000ULL;
                result.lease_end_counter_ = counter;
                return result;
            }

            // Also below the anchor: a counter read before the anchor was taken, or on a core whose counter is
            // behind. 0 for a counter that would land before the epoch.
            inline uint64_t epoch_ms_at(const anchor& from, uint64_t counter)
            {
                uint64_t whole_ms = 0;
                if (counter >= from.base_counter_) {
                    const uint64_t fraction = bq::bq_umul128(counter - from.base_counter_, from.ms_mul_, whole_ms);
                    const uint64_t sum = fraction + from.base_ms_fraction_;
                    return from.base_ms_ + whole_ms + (sum < fraction ? 1ULL : 0ULL);
                }
                const uint64_t fraction = bq::bq_umul128(from.base_counter_ - counter, from.ms_mul_, whole_ms);
                const uint64_t back_ms = whole_ms + (fraction > from.base_ms_fraction_ ? 1ULL : 0ULL);
                return back_ms < from.base_ms_ ? from.base_ms_ - back_ms : 0;
            }

            // Takes an anchor from the wall clock. Returns false when the counter is not usable yet or another
            // thread is already taking one; both leave the current anchor in place.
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
                // attempts is kept; one wider than a millisecond would be worse than the anchor in use.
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
                    const uint64_t frequency = counter_frequency(at, wall_ns);
                    if (frequency >= min_frequency() && best_width <= frequency / 1000ULL) {
                        anchor next = make_anchor(at, wall_ns, frequency);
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
                    // Back off in counter ticks, and keep the current anchor with its lease expired after the
                    // backoff, so the next read retries then rather than immediately.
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
                if (usable) {
                    cache.anchor_ = current;
                }
                return usable;
            }

            // Moves the cache to the millisecond of counter and returns it, or 0 when there is no usable anchor
            // yet and the caller has to fall back to the system clock.
            template <typename SYNC>
            inline uint64_t advance(fast_clock_thread_cache& cache, uint64_t counter, const SYNC& sync)
            {
                if (counter >= cache.anchor_.lease_end_counter_) {
                    // a thread whose copy cannot be replaced keeps using it: the counter is still exact
                    if (!adopt_anchor(cache, counter, sync) && cache.anchor_.ms_mul_ == 0) {
                        count(anchor_state<>::unavailable_reads_);
                        return 0;
                    }
                }
                const anchor& from = cache.anchor_;
                uint64_t epoch_ms = epoch_ms_at(from, counter);
                if (epoch_ms < cache.epoch_ms_ && cache.epoch_ms_ - epoch_ms <= max_backward_hold_ms()) {
                    epoch_ms = cache.epoch_ms_;
                }
                cache.epoch_ms_ = epoch_ms;
                uint64_t next = 0;
                if (epoch_ms >= from.base_ms_ && epoch_ms - from.base_ms_ < 60000ULL) {
                    next = from.base_counter_ + (epoch_ms - from.base_ms_ + 1ULL) * from.ticks_per_ms_;
                }
                if (next <= counter) {
                    next = counter + from.ticks_per_ms_;
                }
                if (from.lease_end_counter_ > counter && next > from.lease_end_counter_) {
                    next = from.lease_end_counter_;
                }
                cache.next_ms_counter_ = next;
                return epoch_ms;
            }

            template <typename SYNC>
            bq_forceinline bool counter_to_epoch_ms(fast_clock_thread_cache& cache, uint64_t counter, const SYNC& sync, uint64_t& out_epoch_ms)
            {
                BQ_LIKELY_IF(counter < cache.next_ms_counter_)
                {
                    out_epoch_ms = cache.epoch_ms_;
                    return true;
                }
                out_epoch_ms = advance(cache, counter, sync);
                return out_epoch_ms != 0;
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
            return fast_clock_detail::counter_to_epoch_ms(cache, fast_clock_detail::read_counter(), sync, out_epoch_ms);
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

        // The raw counter, for a timestamp that is converted later. False where there is no counter.
        bq_forceinline bool fast_clock_read_counter(uint64_t& out_counter)
        {
#if defined(BQ_FAST_CLOCK_SUPPORTED)
            out_counter = fast_clock_detail::read_counter();
            return true;
#else
            out_counter = 0;
            return false;
#endif
        }

        // Converts a counter read earlier, on any thread, with the cache of fast_clock_read_epoch_ms: a counter below
        // the cached millisecond gets that millisecond, as a caller that keeps its output monotonic would. False: no anchor.
        bq_forceinline bool fast_clock_counter_to_epoch_ms(fast_clock_thread_cache& cache, uint64_t counter, uint64_t& out_epoch_ms)
        {
            return fast_clock_detail::counter_to_epoch_ms(cache, counter, fast_clock_sync_epoch_ns, out_epoch_ms);
        }

        // The current anchor. False while there is none yet.
        inline bool fast_clock_get_anchor(fast_clock_anchor& out_anchor)
        {
            fast_clock_detail::anchor current;
            if (!fast_clock_detail::load_anchor(current) || current.counter_frequency_ == 0) {
                return false;
            }
            uint64_t fraction_ns = 0;
            bq::bq_umul128(current.base_ms_fraction_, fast_clock_detail::ns_per_ms(), fraction_ns);
            out_anchor.counter_ = current.base_counter_;
            out_anchor.epoch_ns_ = current.base_ms_ * fast_clock_detail::ns_per_ms() + fraction_ns;
            out_anchor.frequency_ = current.counter_frequency_;
            return true;
        }

        // Epoch milliseconds of counter by a stored anchor, also for a counter before it. 0 for an invalid anchor.
        inline uint64_t fast_clock_anchor_epoch_ms(const fast_clock_anchor& from, uint64_t counter)
        {
            if (from.frequency_ < fast_clock_detail::min_frequency()) {
                return 0;
            }
            return fast_clock_detail::epoch_ms_at(fast_clock_detail::make_anchor(from.counter_, from.epoch_ns_, from.frequency_), counter);
        }

        // Keeps the anchor fresh for threads that read the clock rarely: a background thread that calls this
        // periodically keeps the system clock off every other reader. True when it published a new anchor.
        inline bool fast_clock_keep_fresh()
        {
#if defined(BQ_FAST_CLOCK_SUPPORTED)
            fast_clock_detail::anchor current;
            if (!fast_clock_detail::load_anchor(current)) {
                return false;
            }
            const uint64_t counter = fast_clock_detail::read_counter();
            // Refresh at the half way point: a renewer that ran at the lease period itself would always lose
            // the race with the readers.
            if (current.lease_end_counter_ > current.base_counter_) {
                if (counter < current.base_counter_ + (current.lease_end_counter_ - current.base_counter_) / 2) {
                    return false;
                }
            }
            uint64_t lease_ms = 0;
            return fast_clock_detail::renew_anchor(counter, fast_clock_sync_epoch_ns, lease_ms);
#else
            return false;
#endif
        }

        inline void fast_clock_get_stats(fast_clock_stats& out_stats)
        {
            out_stats.renewals_ = fast_clock_detail::anchor_state<>::renewals_.load_relaxed();
            out_stats.failed_renewals_ = fast_clock_detail::anchor_state<>::failed_renewals_.load_relaxed();
            out_stats.unavailable_reads_ = fast_clock_detail::anchor_state<>::unavailable_reads_.load_relaxed();
            out_stats.rate_mismatches_ = fast_clock_detail::anchor_state<>::rate_mismatches_.load_relaxed();
        }

#if defined(BQ_UNIT_TEST)
        // Expires the lease so that the next read re-takes the anchor.
        inline void fast_clock_expire_anchor()
        {
            fast_clock_detail::anchor current;
            if (fast_clock_detail::load_anchor(current)) {
                current.lease_end_counter_ = 0;
                fast_clock_detail::publish_anchor(current);
            }
        }
#endif
    }
    BQ_MODULE_EXPORT_END
}
