// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// What the processor and the operating system counted while a piece of work
/// ran. Which counters exist depends on the system and on what it allows, so
/// every value may be missing and says why. Nothing here throws because the
/// system refuses.

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

namespace Canonique::Catch3
{
    /// What is counted.
    enum class Counter : std::uint8_t
    {
        /// CPU time of the thread, in nanoseconds.
        kCpuTime,
        /// Processor cycles.
        kCycles,
        /// Instructions retired.
        kInstructions,
        /// Branch instructions retired.
        kBranches,
        /// Branches the processor predicted wrongly.
        kBranchMisses,
        /// Memory accesses that missed the caches, usually the last level.
        kCacheMisses,
        /// Page faults, minor and major.
        kPageFaults,
        /// Context switches, voluntary and not.
        kContextSwitches,
    };

    /// The number of Counter enumerators.
    inline constexpr std::size_t kCounterCount = 8;

    /// Whether a counter has a value, and why it has none.
    enum class CounterStatus : std::uint8_t
    {
        /// The value was counted.
        kOk,
        /// This system, or this build of it, cannot count this.
        kUnsupported,
        /// The system refused, as Linux does for perf_event_paranoid above 2
        /// and many containers do.
        kPermissionDenied,
        /// There is no such hardware counter, as in most virtual machines.
        kNoHardwareCounter,
        /// The counter was opened but never ran while it was measured.
        kNotCounted,
        /// Nothing was started.
        kNotStarted,
        /// The call came from a thread other than the counted one.
        kOtherThread,
        /// A call into the system failed; the error number says how.
        kSystemError,
    };

    /// Whose work a value counts.
    enum class CounterScope : std::uint8_t
    {
        /// The calling thread alone.
        kThread,
        /// Every thread of the process together.
        kProcess,
    };

    /// The counter as a lower-case phrase, such as "branch misses".
    [[nodiscard]] std::string_view
    CounterName(Counter counter) noexcept;

    /// The status as a lower-case phrase, such as "permission denied".
    [[nodiscard]] std::string_view
    CounterStatusName(CounterStatus status) noexcept;

    /// One counter over one measurement.
    struct CounterReading final
    {
        /// What was counted between Start and Stop; set only for kOk.
        std::optional<std::uint64_t> value;
        /// kOk, or why there is no value.
        CounterStatus status = CounterStatus::kNotStarted;
        /// Whose work the value counts.
        CounterScope scope = CounterScope::kThread;
        /// The value counts work of the operating system done for the thread
        /// or process too, not only its own instructions.
        bool includesKernel = false;
        /// The share of the measurement during which the processor counted
        /// this, from 0 to 1. Below 1 the counters were shared with others and
        /// the value is an estimate scaled up to the whole measurement.
        double countedFraction = 1.0;
        /// The errno or GetLastError value behind a failure, or 0.
        int systemError = 0;
    };

    /// Every counter over one measurement.
    struct CounterReadings final
    {
        /// Indexed by the value of Counter.
        std::array<CounterReading, kCounterCount> readings{};

        /// The reading of `counter`.
        [[nodiscard]] const CounterReading &
        operator[](Counter counter) const noexcept
        {
            return readings[static_cast<std::size_t>(counter)];
        }

        /// The reading of `counter`.
        [[nodiscard]] CounterReading &
        operator[](Counter counter) noexcept
        {
            return readings[static_cast<std::size_t>(counter)];
        }

        /// Instructions for each cycle; nothing unless both were counted over
        /// the same time and there were cycles.
        [[nodiscard]] std::optional<double>
        InstructionsPerCycle() const noexcept;
    };

    namespace Detail
    {
        class CounterSystem;
        struct CounterState;
    } // namespace Detail

    /// The counters of one thread: the one that makes the object. Opening them
    /// costs system calls, so keep the object and start and stop it for each
    /// measurement. What the system refuses is found out then and reported in
    /// every reading.
    class ThreadCounters final
    {
    public:
        /// Open the counters of this system for the calling thread.
        ThreadCounters();

        /// Count with the given calls into the system. For tests.
        explicit ThreadCounters(std::unique_ptr<Detail::CounterSystem> system);

        ThreadCounters(const ThreadCounters &) = delete;
        ThreadCounters &
        operator=(const ThreadCounters &) = delete;
        /// Take the counters of `other`, which is left with none.
        ThreadCounters(ThreadCounters &&other) noexcept;
        /// Close these counters and take those of `other`.
        ThreadCounters &
        operator=(ThreadCounters &&other) noexcept;
        ~ThreadCounters();

        /// Begin a measurement, dropping one that was not stopped. Call it on
        /// the thread that made the object; on another one it begins nothing.
        void
        Start() noexcept;

        /// End the measurement and return what was counted since Start. Without
        /// a Start every reading is kNotStarted. Off the counted thread every
        /// reading is kOtherThread.
        [[nodiscard]] CounterReadings
        Stop() noexcept;

    private:
        std::unique_ptr<Detail::CounterState> state_;
    };
} // namespace Canonique::Catch3
