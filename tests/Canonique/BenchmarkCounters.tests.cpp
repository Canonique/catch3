// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/BenchmarkSystem.hpp>
#include <Canonique/Catch3/Benchmark/Counters.hpp>
#include <Canonique/Catch3/Benchmark/Optimizer.hpp>
#include <Progmasoft/Catch3.hpp>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using Canonique::Catch3::Counter;
using Canonique::Catch3::CounterName;
using Canonique::Catch3::CounterReadings;
using Canonique::Catch3::CounterScope;
using Canonique::Catch3::CounterStatus;
using Canonique::Catch3::CounterStatusName;
using Canonique::Catch3::Detail::CounterSystem;
using Canonique::Catch3::Detail::CounterTotals;
using Canonique::Catch3::Detail::EventErrorStatus;
using Canonique::Catch3::Detail::MakeCounterSystem;
using Canonique::Catch3::Detail::OpenedEvent;
using Canonique::Catch3::DoNotOptimize;
using Canonique::Catch3::kCounterCount;
using Canonique::Catch3::ThreadCounters;

namespace
{
    /// What the fake system does and what it was asked to do. The test keeps
    /// it, since the counters own the system.
    struct Script
    {
        bool hasEvents = true;
        /// Events the system refuses, with the errno value.
        std::map<Counter, int> refused;
        /// Events that cannot join a group that has a leader.
        std::map<Counter, int> refusedAsMember;
        /// The totals of each read, in order; the last one repeats.
        std::vector<CounterTotals> totals{ CounterTotals{} };
        /// The words of each read of a group, by its leader.
        std::map<int, std::vector<std::vector<std::uint64_t>>> reads;
        std::map<int, int> enableError;
        std::map<int, int> disableError;
        std::map<int, int> readError;
        std::vector<std::string> calls;

        std::size_t totalsRead = 0;
        std::map<int, std::size_t> groupsRead;
        int nextDescriptor = 10;
    };

    [[nodiscard]] std::string
    Name(Counter counter)
    {
        return std::string(CounterName(counter));
    }

    class FakeSystem final: public CounterSystem
    {
    public:
        explicit FakeSystem(Script &script)
            : script_(script)
        {}

        CounterTotals
        ReadTotals() noexcept override
        {
            script_.calls.emplace_back("totals");
            const std::size_t last = script_.totals.size() - 1;
            const std::size_t next
                = script_.totalsRead < last ? script_.totalsRead : last;
            ++script_.totalsRead;
            return script_.totals[next];
        }

        bool
        CountsAsEvent(Counter counter) const noexcept override
        {
            return script_.hasEvents && counter != Counter::kCpuTime
                   && counter != Counter::kPageFaults
                   && counter != Counter::kContextSwitches;
        }

        OpenedEvent
        OpenEvent(Counter counter, int leader) noexcept override
        {
            const std::string call
                = "open " + Name(counter) + " in " + std::to_string(leader);
            script_.calls.push_back(call);
            if (const auto found = script_.refused.find(counter);
                found != script_.refused.end())
            {
                return { -1, found->second };
            }
            if (const auto found = script_.refusedAsMember.find(counter);
                leader != -1 && found != script_.refusedAsMember.end())
            {
                return { -1, found->second };
            }
            return { script_.nextDescriptor++, 0 };
        }

        int
        EnableGroup(int leader) noexcept override
        {
            script_.calls.push_back("enable " + std::to_string(leader));
            return script_.enableError[leader];
        }

        int
        DisableGroup(int leader) noexcept override
        {
            script_.calls.push_back("disable " + std::to_string(leader));
            return script_.disableError[leader];
        }

        int
        ReadGroup(int leader,
                  std::uint64_t *words,
                  std::size_t count) noexcept override
        {
            script_.calls.push_back("read " + std::to_string(leader));
            if (script_.readError[leader] != 0)
            {
                return script_.readError[leader];
            }
            const auto &reads = script_.reads[leader];
            const std::size_t next = script_.groupsRead[leader]++;
            if (next >= reads.size() || reads[next].size() != count)
            {
                return EIO;
            }
            for (std::size_t word = 0; word < count; ++word)
            {
                words[word] = reads[next][word];
            }
            return 0;
        }

        void
        CloseEvent(int descriptor) noexcept override
        {
            script_.calls.push_back("close " + std::to_string(descriptor));
        }

    private:
        Script &script_;
    };

    /// A system that has totals only, as those of macOS and Windows.
    class TotalsSystem final: public CounterSystem
    {
    public:
        explicit TotalsSystem(std::vector<CounterTotals> totals)
            : totals_(std::move(totals))
        {}

        CounterTotals
        ReadTotals() noexcept override
        {
            const CounterTotals totals = totals_[next_];
            if (next_ + 1 < totals_.size())
            {
                ++next_;
            }
            return totals;
        }

    private:
        std::vector<CounterTotals> totals_;
        std::size_t next_ = 0;
    };

    [[nodiscard]] ThreadCounters
    Counting(Script &script)
    {
        return ThreadCounters(std::make_unique<FakeSystem>(script));
    }

    void
    Set(CounterTotals &totals,
        Counter counter,
        std::uint64_t value,
        CounterScope scope = CounterScope::kThread,
        unsigned width = 64)
    {
        auto &total = totals[static_cast<std::size_t>(counter)];
        total.status = CounterStatus::kOk;
        total.value = value;
        total.scope = scope;
        total.width = width;
    }

    /// The two groups of a machine with all events: 10 leads cycles and
    /// instructions, 12 leads branches, their misses and cache misses. Both
    /// run all the time.
    void
    ScriptGroups(Script &script)
    {
        script.reads[10]
            = { { 2, 100, 100, 5000, 7000 }, { 2, 1100, 1100, 9000, 17000 } };
        script.reads[12]
            = { { 3, 100, 100, 10, 20, 30 }, { 3, 1100, 1100, 110, 25, 37 } };
    }
} // namespace

TEST_CASE("Counters open events in two groups and measure between reads",
          "[canonique][benchmark][counters]")
{
    Script script;
    ScriptGroups(script);
    CounterTotals before{};
    CounterTotals after{};
    Set(before, Counter::kCpuTime, 1000);
    Set(after, Counter::kCpuTime, 4000);
    Set(before, Counter::kPageFaults, 3);
    Set(after, Counter::kPageFaults, 8);
    Set(before, Counter::kContextSwitches, 2);
    Set(after, Counter::kContextSwitches, 2);
    script.totals = { before, after };

    {
        auto counters = Counting(script);
        CHECK(script.calls
              == std::vector<std::string>{ "open cycles in -1",
                                           "open instructions in 10",
                                           "open branches in -1",
                                           "open branch misses in 12",
                                           "open cache misses in 12" });
        script.calls.clear();

        counters.Start();
        // The events start after everything else has been read.
        CHECK(script.calls
              == std::vector<std::string>{ "read 10",
                                           "read 12",
                                           "totals",
                                           "enable 10",
                                           "enable 12" });
        script.calls.clear();

        const CounterReadings readings = counters.Stop();
        // And they stop before.
        CHECK(script.calls
              == std::vector<std::string>{ "disable 10",
                                           "disable 12",
                                           "totals",
                                           "read 10",
                                           "read 12" });
        script.calls.clear();

        const std::array<std::pair<Counter, std::uint64_t>, kCounterCount>
            expected{ {
                { Counter::kCpuTime, 3000 },
                { Counter::kCycles, 4000 },
                { Counter::kInstructions, 10000 },
                { Counter::kBranches, 100 },
                { Counter::kBranchMisses, 5 },
                { Counter::kCacheMisses, 7 },
                { Counter::kPageFaults, 5 },
                { Counter::kContextSwitches, 0 },
            } };
        for (const auto &[counter, value] : expected)
        {
            INFO(CounterName(counter));
            CHECK(readings[counter].status == CounterStatus::kOk);
            CHECK(readings[counter].value == value);
            CHECK(readings[counter].scope == CounterScope::kThread);
            CHECK(readings[counter].countedFraction == 1.0);
        }
        CHECK_FALSE(readings[Counter::kCycles].includesKernel);
        CHECK(readings[Counter::kCpuTime].includesKernel);
        REQUIRE(readings.InstructionsPerCycle().has_value());
        CHECK(*readings.InstructionsPerCycle() == 2.5);
    }
    // Members are closed before their leader.
    CHECK(script.calls
          == std::vector<std::string>{ "close 11",
                                       "close 10",
                                       "close 14",
                                       "close 13",
                                       "close 12" });
}

TEST_CASE("Counters that shared the processor are scaled up",
          "[canonique][benchmark][counters]")
{
    Script script;
    ScriptGroups(script);
    // The first group was enabled for 1000 and ran for 250 of it.
    script.reads[10] = { { 2, 100, 100, 0, 0 }, { 2, 1100, 350, 1000, 3000 } };
    auto counters = Counting(script);

    counters.Start();
    const CounterReadings readings = counters.Stop();

    CHECK(readings[Counter::kCycles].status == CounterStatus::kOk);
    CHECK(readings[Counter::kCycles].value == 4000);
    CHECK(readings[Counter::kCycles].countedFraction == 0.25);
    CHECK(readings[Counter::kInstructions].value == 12000);
    CHECK(readings.InstructionsPerCycle() == 3.0);
    // The other group ran all the time and is not scaled.
    CHECK(readings[Counter::kBranches].value == 100);
    CHECK(readings[Counter::kBranches].countedFraction == 1.0);
}

TEST_CASE("A group that never ran on the processor has no value",
          "[canonique][benchmark][counters]")
{
    Script script;
    ScriptGroups(script);
    script.reads[10] = { { 2, 100, 100, 0, 0 }, { 2, 900, 100, 0, 0 } };
    auto counters = Counting(script);

    counters.Start();
    const CounterReadings readings = counters.Stop();

    CHECK(readings[Counter::kCycles].status == CounterStatus::kNotCounted);
    CHECK_FALSE(readings[Counter::kCycles].value.has_value());
    CHECK(readings[Counter::kCycles].countedFraction == 0.0);
    CHECK(readings[Counter::kInstructions].status
          == CounterStatus::kNotCounted);
    CHECK_FALSE(readings.InstructionsPerCycle().has_value());
    CHECK(readings[Counter::kBranches].status == CounterStatus::kOk);
}

TEST_CASE("Refused events say why and leave the others",
          "[canonique][benchmark][counters]")
{
    struct Case
    {
        int error;
        CounterStatus status;
    };
    const auto refusal
        = GENERATE(Case{ EACCES, CounterStatus::kPermissionDenied },
                   Case{ EPERM, CounterStatus::kPermissionDenied },
                   Case{ ENOENT, CounterStatus::kNoHardwareCounter },
                   Case{ ENODEV, CounterStatus::kNoHardwareCounter },
                   Case{ EOPNOTSUPP, CounterStatus::kNoHardwareCounter },
                   Case{ ENOSYS, CounterStatus::kUnsupported },
                   Case{ EMFILE, CounterStatus::kSystemError });
    CHECK(EventErrorStatus(refusal.error) == refusal.status);

    Script script;
    for (const Counter counter : { Counter::kCycles,
                                   Counter::kInstructions,
                                   Counter::kBranches,
                                   Counter::kBranchMisses,
                                   Counter::kCacheMisses })
    {
        script.refused[counter] = refusal.error;
    }
    CounterTotals after{};
    Set(after, Counter::kCpuTime, 50);
    CounterTotals before{};
    Set(before, Counter::kCpuTime, 20);
    script.totals = { before, after };

    {
        auto counters = Counting(script);
        counters.Start();
        const CounterReadings readings = counters.Stop();

        for (const Counter counter : { Counter::kCycles,
                                       Counter::kInstructions,
                                       Counter::kBranches,
                                       Counter::kBranchMisses,
                                       Counter::kCacheMisses })
        {
            INFO(CounterName(counter));
            CHECK(readings[counter].status == refusal.status);
            CHECK(readings[counter].systemError == refusal.error);
            CHECK_FALSE(readings[counter].value.has_value());
        }
        CHECK(readings[Counter::kCpuTime].value == 30);
    }
    // Nothing was opened, so nothing is started, read or closed.
    for (const auto &call : script.calls)
    {
        INFO(call);
        CHECK((call == "totals" || call.rfind("open ", 0) == 0));
    }
}

TEST_CASE("The next event leads when the first is refused",
          "[canonique][benchmark][counters]")
{
    Script script;
    script.refused[Counter::kBranches] = ENOENT;
    script.reads[10] = { { 2, 0, 0, 0, 0 }, { 2, 10, 10, 4, 8 } };
    script.reads[12] = { { 2, 0, 0, 0, 0 }, { 2, 10, 10, 2, 3 } };
    auto counters = Counting(script);

    CHECK(script.calls
          == std::vector<std::string>{ "open cycles in -1",
                                       "open instructions in 10",
                                       "open branches in -1",
                                       "open branch misses in -1",
                                       "open cache misses in 12" });
    counters.Start();
    const CounterReadings readings = counters.Stop();
    CHECK(readings[Counter::kBranches].status
          == CounterStatus::kNoHardwareCounter);
    CHECK(readings[Counter::kBranchMisses].value == 2);
    CHECK(readings[Counter::kCacheMisses].value == 3);
}

TEST_CASE("An event that cannot join its group is counted alone",
          "[canonique][benchmark][counters]")
{
    Script script;
    ScriptGroups(script);
    script.refusedAsMember[Counter::kCacheMisses] = EINVAL;
    script.reads[12] = { { 2, 0, 0, 0, 0 }, { 2, 10, 10, 90, 6 } };
    script.reads[14] = { { 1, 0, 0, 0 }, { 1, 10, 5, 4 } };
    auto counters = Counting(script);

    CHECK(script.calls.size() == 6);
    CHECK(script.calls[4] == "open cache misses in 12");
    CHECK(script.calls[5] == "open cache misses in -1");
    counters.Start();
    const CounterReadings readings = counters.Stop();
    CHECK(readings[Counter::kBranches].value == 90);
    CHECK(readings[Counter::kCacheMisses].value == 8);
    CHECK(readings[Counter::kCacheMisses].countedFraction == 0.5);
}

TEST_CASE("A failed call spoils the readings of its group only",
          "[canonique][benchmark][counters]")
{
    Script script;
    ScriptGroups(script);
    const std::string failing
        = GENERATE(as<std::string>{}, "enable", "disable", "read");
    if (failing == "enable")
    {
        script.enableError[10] = EBUSY;
    }
    else if (failing == "disable")
    {
        script.disableError[10] = EBUSY;
    }
    else
    {
        script.readError[10] = EBUSY;
    }
    auto counters = Counting(script);

    counters.Start();
    const CounterReadings readings = counters.Stop();

    INFO(failing);
    CHECK(readings[Counter::kCycles].status == CounterStatus::kSystemError);
    CHECK(readings[Counter::kCycles].systemError == EBUSY);
    CHECK_FALSE(readings[Counter::kCycles].value.has_value());
    CHECK(readings[Counter::kBranches].value == 100);
}

TEST_CASE("A group that is not the one opened is an error",
          "[canonique][benchmark][counters]")
{
    Script script;
    ScriptGroups(script);
    script.reads[10] = { { 1, 0, 0, 0, 0 }, { 1, 10, 10, 1, 1 } };
    auto counters = Counting(script);

    counters.Start();
    const CounterReadings readings = counters.Stop();

    CHECK(readings[Counter::kCycles].status == CounterStatus::kSystemError);
    CHECK(readings[Counter::kCycles].systemError == EIO);
}

TEST_CASE("Running totals wrap at their width and keep their failures",
          "[canonique][benchmark][counters]")
{
    CounterTotals before{};
    CounterTotals after{};
    // A 32-bit total that passed its end.
    Set(before, Counter::kPageFaults, 0xFFFFFFF0U, CounterScope::kProcess, 32);
    Set(after, Counter::kPageFaults, 0x10U, CounterScope::kProcess, 32);
    Set(before, Counter::kCycles, 100, CounterScope::kProcess);
    Set(after, Counter::kCycles, 600, CounterScope::kProcess);
    // A total that could not be read at Start stays unread.
    before[static_cast<std::size_t>(Counter::kContextSwitches)].status
        = CounterStatus::kPermissionDenied;
    before[static_cast<std::size_t>(Counter::kContextSwitches)].systemError = 5;
    Set(after, Counter::kContextSwitches, 9);
    // And one that could not be read at Stop.
    Set(before, Counter::kCpuTime, 1);
    after[static_cast<std::size_t>(Counter::kCpuTime)].status
        = CounterStatus::kSystemError;
    after[static_cast<std::size_t>(Counter::kCpuTime)].systemError = 22;
    ThreadCounters counters(std::make_unique<TotalsSystem>(
        std::vector<CounterTotals>{ before, after }));

    counters.Start();
    const CounterReadings readings = counters.Stop();

    CHECK(readings[Counter::kPageFaults].value == 0x20U);
    CHECK(readings[Counter::kPageFaults].scope == CounterScope::kProcess);
    CHECK(readings[Counter::kCycles].value == 500);
    CHECK(readings[Counter::kContextSwitches].status
          == CounterStatus::kPermissionDenied);
    CHECK(readings[Counter::kContextSwitches].systemError == 5);
    CHECK(readings[Counter::kCpuTime].status == CounterStatus::kSystemError);
    CHECK(readings[Counter::kCpuTime].systemError == 22);
    // A system without events has no instructions to offer.
    CHECK(readings[Counter::kInstructions].status
          == CounterStatus::kUnsupported);
}

TEST_CASE("Counters that were not started have no values",
          "[canonique][benchmark][counters]")
{
    Script script;
    ScriptGroups(script);
    auto counters = Counting(script);

    const CounterReadings unstarted = counters.Stop();
    counters.Start();
    const CounterReadings first = counters.Stop();
    const CounterReadings second = counters.Stop();

    CHECK(first[Counter::kCycles].status == CounterStatus::kOk);
    for (std::size_t index = 0; index < kCounterCount; ++index)
    {
        CHECK(unstarted.readings[index].status == CounterStatus::kNotStarted);
        CHECK(second.readings[index].status == CounterStatus::kNotStarted);
        CHECK_FALSE(second.readings[index].value.has_value());
    }
}

TEST_CASE("A second start drops the measurement that was not stopped",
          "[canonique][benchmark][counters]")
{
    Script script;
    script.reads[10] = { { 2, 0, 0, 0, 0 },
                         { 2, 100, 100, 5000, 7000 },
                         { 2, 1100, 1100, 9000, 17000 } };
    script.reads[12] = { { 3, 0, 0, 0, 0, 0 },
                         { 3, 100, 100, 10, 20, 30 },
                         { 3, 1100, 1100, 110, 25, 37 } };
    auto counters = Counting(script);

    counters.Start();
    script.calls.clear();
    counters.Start();
    const std::vector<std::string> again{
        "disable 10", "disable 12", "read 10",   "read 12",
        "totals",     "enable 10",  "enable 12",
    };
    CHECK(script.calls == again);
    const CounterReadings readings = counters.Stop();

    CHECK(readings[Counter::kCycles].value == 4000);
    CHECK(readings[Counter::kBranches].value == 100);
}

TEST_CASE("Estimates from different times give no instructions per cycle",
          "[canonique][benchmark][counters]")
{
    Script script;
    ScriptGroups(script);
    // The instructions cannot be counted with the cycles, and run alone.
    script.refusedAsMember[Counter::kInstructions] = EINVAL;
    script.reads[10] = { { 1, 0, 0, 0 }, { 1, 1000, 1000, 500 } };
    const bool shared = GENERATE(false, true);
    script.reads[11]
        = { { 1, 0, 0, 0 }, { 1, 1000, shared ? 500U : 1000U, 700 } };
    auto counters = Counting(script);

    counters.Start();
    const CounterReadings readings = counters.Stop();

    CHECK(readings[Counter::kCycles].value == 500);
    CHECK(readings[Counter::kInstructions].value == (shared ? 1400 : 700));
    CHECK(readings.InstructionsPerCycle().has_value() != shared);
}

TEST_CASE("Counters belong to the thread that made them",
          "[canonique][benchmark][counters]")
{
    Script script;
    ScriptGroups(script);
    auto counters = Counting(script);
    CounterReadings stoppedElsewhere;

    std::thread([&] {
        counters.Start();
    }).join();
    const CounterReadings startedElsewhere = counters.Stop();
    script.calls.clear();
    counters.Start();
    const std::vector<std::string> started = script.calls;
    std::thread([&] {
        stoppedElsewhere = counters.Stop();
        counters.Start();
    }).join();

    // Nothing another thread calls disturbs the measurement.
    CHECK(script.calls == started);
    CHECK(counters.Stop()[Counter::kCycles].value == 4000);
    for (std::size_t index = 0; index < kCounterCount; ++index)
    {
        CHECK(stoppedElsewhere.readings[index].status
              == CounterStatus::kOtherThread);
        CHECK(startedElsewhere.readings[index].status
              == CounterStatus::kOtherThread);
    }
}

TEST_CASE("Moved counters take the events along",
          "[canonique][benchmark][counters]")
{
    Script script;
    ScriptGroups(script);
    {
        auto first = Counting(script);
        ThreadCounters second = std::move(first);
        // What is left behind counts nothing.
        // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
        first.Start(); // cppcheck-suppress accessMoved
        // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
        CHECK(first.Stop()[Counter::kCycles].status
              == CounterStatus::kNotStarted);
        second.Start();
        CHECK(second.Stop()[Counter::kCycles].value == 4000);
        script.calls.clear();
    }
    const std::vector<std::string> closed{
        "close 11", "close 10", "close 14", "close 13", "close 12",
    };
    CHECK(script.calls == closed);
}

TEST_CASE("Counters and statuses have names",
          "[canonique][benchmark][counters]")
{
    CHECK(CounterName(Counter::kCpuTime) == "cpu time");
    CHECK(CounterName(Counter::kContextSwitches) == "context switches");
    CHECK(CounterStatusName(CounterStatus::kOk) == "ok");
    CHECK(CounterStatusName(CounterStatus::kPermissionDenied)
          == "permission denied");
    CHECK(CounterStatusName(CounterStatus::kNoHardwareCounter)
          == "no such hardware counter");
}

// What follows asks this machine. It may have no processor counters, and it
// may refuse them, so nothing here asks for one.
TEST_CASE("The counters of this system have a value or a reason",
          "[canonique][benchmark][counters]")
{
    ThreadCounters counters;

    for (int round = 0; round < 2; ++round)
    {
        counters.Start();
        std::vector<int> touched(100000, 1);
        DoNotOptimize(touched.data());
        const CounterReadings readings = counters.Stop();

        for (std::size_t index = 0; index < kCounterCount; ++index)
        {
            const auto &reading = readings.readings[index];
            INFO(CounterName(static_cast<Counter>(index))
                 << ": " << CounterStatusName(reading.status) << ", error "
                 << reading.systemError);
            CHECK(reading.value.has_value()
                  == (reading.status == CounterStatus::kOk));
            CHECK(reading.status != CounterStatus::kNotStarted);
            CHECK(reading.status != CounterStatus::kOtherThread);
            CHECK(reading.countedFraction >= 0.0);
            CHECK(reading.countedFraction <= 1.0);
        }
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
        CHECK(readings[Counter::kCpuTime].status == CounterStatus::kOk);
        CHECK(readings[Counter::kCpuTime].scope == CounterScope::kThread);
#endif
#if defined(__linux__)
        CHECK(readings[Counter::kPageFaults].status == CounterStatus::kOk);
        CHECK(readings[Counter::kContextSwitches].status == CounterStatus::kOk);
        if (const auto instructions = readings[Counter::kInstructions].value)
        {
            CHECK(*instructions > 0);
        }
#endif
    }
}

#if defined(__linux__)
TEST_CASE("The Linux calls report the errors of the kernel",
          "[canonique][benchmark][counters]")
{
    const auto system = MakeCounterSystem();
    std::array<std::uint64_t, 4> words{};

    CHECK(system->EnableGroup(-1) == EBADF);
    CHECK(system->DisableGroup(-1) == EBADF);
    CHECK(system->ReadGroup(-1, words.data(), words.size()) == EBADF);
    CHECK(system->OpenEvent(Counter::kCpuTime, -1).error == ENOSYS);
    CHECK_FALSE(system->CountsAsEvent(Counter::kPageFaults));
    CHECK(system->CountsAsEvent(Counter::kCycles));
}
#endif
