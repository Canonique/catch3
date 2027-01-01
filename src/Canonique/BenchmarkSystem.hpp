// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// The calls into the operating system behind the counters, the pinning and the
// audit of the environment. Tests replace them, so that refusals, shared
// counters and system files can be tried on any machine. Not part of the
// interface.

#include <Canonique/Catch3/Benchmark/Affinity.hpp>
#include <Canonique/Catch3/Benchmark/Counters.hpp>
#include <Canonique/Catch3/Benchmark/Environment.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace Canonique::Catch3::Detail
{
    /// A running total as the system keeps it.
    struct CounterTotal final
    {
        CounterStatus status = CounterStatus::kUnsupported;
        std::uint64_t value = 0;
        CounterScope scope = CounterScope::kThread;
        bool includesKernel = true;
        /// The total starts again at 0 after this many bits: 32 or 64.
        unsigned width = 64;
        int systemError = 0;
    };

    /// Indexed by the value of Counter.
    using CounterTotals = std::array<CounterTotal, kCounterCount>;

    /// The descriptor of an opened event, or -1 and the errno value.
    struct OpenedEvent final
    {
        int descriptor = -1;
        int error = 0;
    };

    /// What a system counts by itself, as running totals, and what it counts
    /// as events that have to be opened, in the way of perf_event_open. The
    /// defaults are those of a system without events.
    class CounterSystem
    {
    public:
        CounterSystem() = default;
        CounterSystem(const CounterSystem &) = delete;
        CounterSystem(CounterSystem &&) = delete;
        CounterSystem &
        operator=(const CounterSystem &) = delete;
        CounterSystem &
        operator=(CounterSystem &&) = delete;
        virtual ~CounterSystem();

        /// The totals for the calling thread or its process. A counter that is
        /// an event is ignored here.
        [[nodiscard]] virtual CounterTotals
        ReadTotals() noexcept = 0;

        /// Whether `counter` is an event.
        [[nodiscard]] virtual bool
        CountsAsEvent(Counter counter) const noexcept;

        /// Open a stopped event of the calling thread that counts user space
        /// only, in the group led by `leader`, or as the leader of a new group
        /// when `leader` is -1.
        [[nodiscard]] virtual OpenedEvent
        OpenEvent(Counter counter, int leader) noexcept;

        /// Start every event of a group. Returns 0 or an errno value.
        [[nodiscard]] virtual int
        EnableGroup(int leader) noexcept;

        /// Stop every event of a group. Returns 0 or an errno value.
        [[nodiscard]] virtual int
        DisableGroup(int leader) noexcept;

        /// Read `count` words of a group: the number of events, the time it
        /// was enabled, the time it ran on the processor, and one value for
        /// each event in the order they joined. Returns 0 or an errno value.
        [[nodiscard]] virtual int
        ReadGroup(int leader, std::uint64_t *words, std::size_t count) noexcept;

        /// Close one event.
        virtual void
        CloseEvent(int descriptor) noexcept;
    };

    /// The counters of the system this is built for.
    [[nodiscard]] std::unique_ptr<CounterSystem>
    MakeCounterSystem();

    /// The status an errno value of opening or using an event stands for.
    [[nodiscard]] CounterStatus
    EventErrorStatus(int error) noexcept;

    /// The success or failure of a call about the CPUs of a thread.
    struct AffinityResult final
    {
        PinStatus status = PinStatus::kOk;
        int systemError = 0;
    };

    /// The CPUs the calling thread may run on.
    class AffinitySystem
    {
    public:
        AffinitySystem() = default;
        AffinitySystem(const AffinitySystem &) = delete;
        AffinitySystem(AffinitySystem &&) = delete;
        AffinitySystem &
        operator=(const AffinitySystem &) = delete;
        AffinitySystem &
        operator=(AffinitySystem &&) = delete;
        virtual ~AffinitySystem();

        /// Put the numbers of the allowed CPUs into `cpus`, in rising order.
        [[nodiscard]] virtual AffinityResult
        ReadCpus(std::vector<int> &cpus) = 0;

        /// Allow exactly `cpus`.
        [[nodiscard]] virtual AffinityResult
        WriteCpus(const std::vector<int> &cpus) = 0;
    };

    /// The affinity calls of the system this is built for.
    [[nodiscard]] AffinitySystem &
    SystemAffinity() noexcept;

    /// AuditEnvironment with the directory that holds what Linux shows in
    /// /sys/devices/system/cpu, empty for none, and the affinity to ask.
    [[nodiscard]] std::vector<EnvironmentFinding>
    AuditEnvironment(const BuildFacts &build,
                     const std::filesystem::path &cpuDirectory,
                     AffinitySystem &affinity);
} // namespace Canonique::Catch3::Detail
