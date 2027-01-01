// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark/Counters.hpp>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "BenchmarkSystem.hpp"

namespace Canonique::Catch3
{
    namespace
    {
        /// The words of a group read before its values: the number of events,
        /// the time enabled and the time running.
        constexpr std::size_t kGroupHeaderWords = 3;

        [[nodiscard]] constexpr std::size_t
        Index(Counter counter) noexcept
        {
            return static_cast<std::size_t>(counter);
        }

        /// The events that are opened together. A group is on the processor
        /// as a whole or not at all, so the two numbers of a ratio cover the
        /// same time. Two small groups also fit a processor with few counters.
        constexpr std::array<Counter, 2> kCycleEvents{ {
            Counter::kCycles,
            Counter::kInstructions,
        } };
        constexpr std::array<Counter, 3> kMissEvents{ {
            Counter::kBranches,
            Counter::kBranchMisses,
            Counter::kCacheMisses,
        } };
    } // namespace

    namespace Detail
    {
        /// Why an event could not be opened.
        struct EventFailure final
        {
            CounterStatus status = CounterStatus::kUnsupported;
            int systemError = 0;
        };

        /// Opened events that are started, stopped and read as one.
        struct EventGroup final
        {
            std::vector<Counter> members;
            /// The first one leads the group.
            std::vector<int> descriptors;
            /// The group as read at Start and at Stop, sized when it is opened
            /// so that measuring allocates nothing.
            std::vector<std::uint64_t> begin;
            std::vector<std::uint64_t> end;
            /// The errno value of the first failed call of this measurement.
            int error = 0;
        };

        struct CounterState final
        {
            explicit CounterState(std::unique_ptr<CounterSystem> calls)
                : system(std::move(calls))
            {}

            CounterState(const CounterState &) = delete;
            CounterState(CounterState &&) = delete;
            CounterState &
            operator=(const CounterState &) = delete;
            CounterState &
            operator=(CounterState &&) = delete;

            ~CounterState()
            {
                // The members of a group are closed before their leader.
                for (const auto &group : groups)
                {
                    for (auto descriptor = group.descriptors.rbegin();
                         descriptor != group.descriptors.rend();
                         ++descriptor)
                    {
                        system->CloseEvent(*descriptor);
                    }
                }
            }

            std::unique_ptr<CounterSystem> system;
            std::thread::id owner = std::this_thread::get_id();
            std::vector<EventGroup> groups;
            std::array<EventFailure, kCounterCount> failures{};
            CounterTotals begin{};
            bool started = false;
            bool startedElsewhere = false;
        };

        CounterStatus
        EventErrorStatus(int error) noexcept
        {
            switch (error)
            {
                case EACCES:
                case EPERM:
                    return CounterStatus::kPermissionDenied;
                case ENOENT:
                case ENODEV:
                case EOPNOTSUPP:
                    return CounterStatus::kNoHardwareCounter;
                case ENOSYS:
                    return CounterStatus::kUnsupported;
                default:
                    return CounterStatus::kSystemError;
            }
        }

        CounterSystem::~CounterSystem() = default;

        bool
        CounterSystem::CountsAsEvent(Counter /*counter*/) const noexcept
        {
            return false;
        }

        OpenedEvent
        CounterSystem::OpenEvent(Counter /*counter*/, int /*leader*/) noexcept
        {
            return { -1, ENOSYS };
        }

        int
        CounterSystem::EnableGroup(int /*leader*/) noexcept
        {
            return ENOSYS;
        }

        int
        CounterSystem::DisableGroup(int /*leader*/) noexcept
        {
            return ENOSYS;
        }

        int
        CounterSystem::ReadGroup(int /*leader*/,
                                 std::uint64_t * /*words*/,
                                 std::size_t /*count*/) noexcept
        {
            return ENOSYS;
        }

        void
        CounterSystem::CloseEvent(int /*descriptor*/) noexcept
        {}
    } // namespace Detail

    namespace
    {
        template<std::size_t kSize>
        void
        OpenGroup(Detail::CounterState &state,
                  const std::array<Counter, kSize> &wanted)
        {
            std::optional<std::size_t> current;
            for (const Counter counter : wanted)
            {
                if (!state.system->CountsAsEvent(counter))
                {
                    continue;
                }
                int leader
                    = current ? state.groups[*current].descriptors.front() : -1;
                auto opened = state.system->OpenEvent(counter, leader);
                if (opened.descriptor < 0 && leader != -1
                    && opened.error == EINVAL)
                {
                    // The processor cannot count this with the others at once.
                    // Alone it can still be counted.
                    leader = -1;
                    opened = state.system->OpenEvent(counter, leader);
                }
                if (opened.descriptor < 0)
                {
                    state.failures[Index(counter)]
                        = { Detail::EventErrorStatus(opened.error),
                            opened.error };
                    continue;
                }
                if (leader == -1)
                {
                    current = state.groups.size();
                    state.groups.emplace_back();
                }
                auto &group = state.groups[*current];
                group.members.push_back(counter);
                group.descriptors.push_back(opened.descriptor);
                group.begin.assign(kGroupHeaderWords + group.members.size(), 0);
                group.end.assign(group.begin.size(), 0);
            }
        }

        /// What an event group counted between its two reads.
        void
        FillFromGroup(const Detail::EventGroup &group,
                      CounterReadings &readings) noexcept
        {
            int error = group.error;
            if (error == 0
                && (group.begin[0] != group.members.size()
                    || group.end[0] != group.members.size()))
            {
                error = EIO;
            }
            const std::uint64_t enabled = group.end[1] - group.begin[1];
            const std::uint64_t running = group.end[2] - group.begin[2];
            for (std::size_t member = 0; member < group.members.size();
                 ++member)
            {
                CounterReading &reading = readings[group.members[member]];
                reading.scope = CounterScope::kThread;
                reading.includesKernel = false;
                if (error != 0)
                {
                    reading.status = Detail::EventErrorStatus(error);
                    reading.systemError = error;
                    continue;
                }
                if (running == 0)
                {
                    reading.status = CounterStatus::kNotCounted;
                    reading.countedFraction = 0.0;
                    continue;
                }
                std::uint64_t value = group.end[kGroupHeaderWords + member]
                                      - group.begin[kGroupHeaderWords + member];
                if (running < enabled)
                {
                    reading.countedFraction = static_cast<double>(running)
                                              / static_cast<double>(enabled);
                    value = static_cast<std::uint64_t>(std::round(
                        static_cast<double>(value) / reading.countedFraction));
                }
                reading.value = value;
                reading.status = CounterStatus::kOk;
            }
        }

        /// What a running total of the system grew by.
        [[nodiscard]] CounterReading
        FromTotals(const Detail::CounterTotal &begin,
                   const Detail::CounterTotal &end) noexcept
        {
            CounterReading reading;
            reading.scope = end.scope;
            reading.includesKernel = end.includesKernel;
            const auto &failed
                = begin.status != CounterStatus::kOk ? begin : end;
            reading.status = failed.status;
            reading.systemError = failed.systemError;
            if (reading.status == CounterStatus::kOk)
            {
                const std::uint64_t mask
                    = end.width >= 64U ? ~std::uint64_t{ 0 }
                                       : (std::uint64_t{ 1 } << end.width) - 1U;
                reading.value = (end.value - begin.value) & mask;
            }
            return reading;
        }

        [[nodiscard]] CounterReadings
        Without(CounterStatus status) noexcept
        {
            CounterReadings readings;
            for (auto &reading : readings.readings)
            {
                reading.status = status;
            }
            return readings;
        }
    } // namespace

    std::string_view
    CounterName(Counter counter) noexcept
    {
        switch (counter)
        {
            case Counter::kCpuTime:
                return "cpu time";
            case Counter::kCycles:
                return "cycles";
            case Counter::kInstructions:
                return "instructions";
            case Counter::kBranches:
                return "branches";
            case Counter::kBranchMisses:
                return "branch misses";
            case Counter::kCacheMisses:
                return "cache misses";
            case Counter::kPageFaults:
                return "page faults";
            case Counter::kContextSwitches:
                return "context switches";
        }
        return "unknown counter";
    }

    std::string_view
    CounterStatusName(CounterStatus status) noexcept
    {
        switch (status)
        {
            case CounterStatus::kOk:
                return "ok";
            case CounterStatus::kUnsupported:
                return "not supported on this system";
            case CounterStatus::kPermissionDenied:
                return "permission denied";
            case CounterStatus::kNoHardwareCounter:
                return "no such hardware counter";
            case CounterStatus::kNotCounted:
                return "never counted";
            case CounterStatus::kNotStarted:
                return "not started";
            case CounterStatus::kOtherThread:
                return "called on another thread";
            case CounterStatus::kSystemError:
                return "system error";
        }
        return "unknown status";
    }

    std::optional<double>
    CounterReadings::InstructionsPerCycle() const noexcept
    {
        const auto &instructions = (*this)[Counter::kInstructions];
        const auto &cycles = (*this)[Counter::kCycles];
        if (!instructions.value || !cycles.value || *cycles.value == 0)
        {
            return std::nullopt;
        }
        // Counted together both have the same share. Otherwise they are
        // estimates from different parts of the work.
        if (instructions.countedFraction < cycles.countedFraction
            || cycles.countedFraction < instructions.countedFraction)
        {
            return std::nullopt;
        }
        return static_cast<double>(*instructions.value)
               / static_cast<double>(*cycles.value);
    }

    ThreadCounters::ThreadCounters()
        : ThreadCounters(Detail::MakeCounterSystem())
    {}

    ThreadCounters::ThreadCounters(
        std::unique_ptr<Detail::CounterSystem> system)
        : state_(std::make_unique<Detail::CounterState>(std::move(system)))
    {
        OpenGroup(*state_, kCycleEvents);
        OpenGroup(*state_, kMissEvents);
    }

    ThreadCounters::ThreadCounters(ThreadCounters &&other) noexcept = default;

    ThreadCounters &
    ThreadCounters::operator=(ThreadCounters &&other) noexcept = default;

    ThreadCounters::~ThreadCounters() = default;

    void
    ThreadCounters::Start() noexcept
    {
        if (!state_)
        {
            return;
        }
        Detail::CounterState &state = *state_;
        state.startedElsewhere = std::this_thread::get_id() != state.owner;
        if (state.startedElsewhere)
        {
            // A measurement of the owner goes on.
            return;
        }
        if (std::exchange(state.started, true))
        {
            // The events of the dropped measurement still run.
            for (const auto &group : state.groups)
            {
                static_cast<void>(
                    state.system->DisableGroup(group.descriptors.front()));
            }
        }
        for (auto &group : state.groups)
        {
            group.error = state.system->ReadGroup(group.descriptors.front(),
                                                  group.begin.data(),
                                                  group.begin.size());
        }
        state.begin = state.system->ReadTotals();
        // The events start last and stop first, closest to the work.
        for (auto &group : state.groups)
        {
            if (group.error == 0)
            {
                group.error
                    = state.system->EnableGroup(group.descriptors.front());
            }
        }
    }

    CounterReadings
    ThreadCounters::Stop() noexcept
    {
        if (!state_)
        {
            return {};
        }
        Detail::CounterState &state = *state_;
        const bool startedElsewhere
            = std::exchange(state.startedElsewhere, false);
        if (std::this_thread::get_id() != state.owner)
        {
            return Without(CounterStatus::kOtherThread);
        }
        if (!std::exchange(state.started, false))
        {
            return startedElsewhere ? Without(CounterStatus::kOtherThread)
                                    : CounterReadings{};
        }

        for (auto &group : state.groups)
        {
            const int error
                = state.system->DisableGroup(group.descriptors.front());
            if (group.error == 0)
            {
                group.error = error;
            }
        }
        const Detail::CounterTotals end = state.system->ReadTotals();

        CounterReadings readings;
        for (std::size_t index = 0; index < kCounterCount; ++index)
        {
            const auto counter = static_cast<Counter>(index);
            CounterReading &reading = readings[counter];
            if (!state.system->CountsAsEvent(counter))
            {
                reading = FromTotals(state.begin[index], end[index]);
                continue;
            }
            // An event that was opened is filled in from its group below.
            reading.status = state.failures[index].status;
            reading.systemError = state.failures[index].systemError;
        }
        for (auto &group : state.groups)
        {
            if (group.error == 0)
            {
                group.error = state.system->ReadGroup(group.descriptors.front(),
                                                      group.end.data(),
                                                      group.end.size());
            }
            FillFromGroup(group, readings);
        }
        return readings;
    }
} // namespace Canonique::Catch3
