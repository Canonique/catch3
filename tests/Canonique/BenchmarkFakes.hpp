// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// A machine for the tests of the benchmark engine, on which time passes and
// counters grow only as a test says, so that nothing depends on real speed.

#include <Canonique/BenchmarkEngine.hpp>
#include <Canonique/BenchmarkSystem.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace BenchmarkFakes
{
    /// Every thread has a time of its own, so that the threads of a contention
    /// benchmark do not move each other's.
    class ManualClock final: public Canonique::Catch3::BenchmarkClock
    {
    public:
        std::int64_t
        Now() noexcept override
        {
            return Time();
        }

        static void
        Advance(std::int64_t nanoseconds) noexcept
        {
            Time() += nanoseconds;
        }

        static void
        Set(std::int64_t nanoseconds) noexcept
        {
            Time() = nanoseconds;
        }

    private:
        static std::int64_t &
        Time() noexcept
        {
            thread_local std::int64_t time = 1000;
            return time;
        }
    };

    /// How the counters of the fake system read.
    struct CounterScript final
    {
        struct Line final
        {
            /// Added by every loop.
            std::uint64_t step = 0;
            Canonique::Catch3::CounterStatus status
                = Canonique::Catch3::CounterStatus::kUnsupported;
            Canonique::Catch3::CounterScope scope
                = Canonique::Catch3::CounterScope::kThread;
        };

        std::array<Line, Canonique::Catch3::kCounterCount> lines{};

        void
        Count(Canonique::Catch3::Counter counter,
              std::uint64_t step,
              Canonique::Catch3::CounterScope scope
              = Canonique::Catch3::CounterScope::kThread)
        {
            lines[static_cast<std::size_t>(counter)]
                = { step, Canonique::Catch3::CounterStatus::kOk, scope };
        }
    };

    /// A counter system that has only running totals. Each read is one step
    /// further, so a Start and a Stop are one step apart.
    class ScriptedCounters final
        : public Canonique::Catch3::Detail::CounterSystem
    {
    public:
        explicit ScriptedCounters(CounterScript script)
            : script_(script)
        {}

        Canonique::Catch3::Detail::CounterTotals
        ReadTotals() noexcept override
        {
            ++reads_;
            Canonique::Catch3::Detail::CounterTotals totals{};
            for (std::size_t index = 0; index < totals.size(); ++index)
            {
                const auto &line = script_.lines[index];
                totals[index].status = line.status;
                totals[index].scope = line.scope;
                totals[index].value = reads_ * line.step;
            }
            return totals;
        }

    private:
        CounterScript script_;
        std::uint64_t reads_ = 0;
    };

    /// A budget as it was reported.
    struct Reported final
    {
        bool passed = false;
        std::string message;
        std::string file;
        int line = 0;
    };

    class FakeSystem: public Canonique::Catch3::Detail::BenchSystem
    {
    public:
        /// No costs to take off and a clock without steps.
        Canonique::Catch3::ClockCalibration calibration;
        /// The next random numbers; the seeded ones follow them.
        std::vector<std::uint64_t> draws;
        std::vector<std::uint64_t> bounds;
        CounterScript counters;
        std::vector<Reported> reports;
        /// How often counters were opened.
        int opened = 0;

        Canonique::Catch3::BenchmarkClock &
        Clock() noexcept override
        {
            return clock_;
        }

        std::uint64_t
        Below(std::uint64_t bound) noexcept override
        {
            bounds.push_back(bound);
            if (next_ < draws.size())
            {
                return draws[next_++] % bound;
            }
            return BenchSystem::Below(bound);
        }

        std::optional<Canonique::Catch3::ClockCalibration>
        Calibration() override
        {
            return calibration;
        }

        std::unique_ptr<Canonique::Catch3::ThreadCounters>
        OpenCounters() override
        {
            const std::scoped_lock lock(mutex_);
            ++opened;
            return std::make_unique<Canonique::Catch3::ThreadCounters>(
                std::make_unique<ScriptedCounters>(counters));
        }

        void
        Report(const Canonique::Catch3::BenchLine &line,
               bool passed,
               std::string message) override
        {
            reports.push_back(
                { passed, std::move(message), line.file, line.line });
        }

    private:
        ManualClock clock_;
        std::mutex mutex_;
        std::size_t next_ = 0;
    };

    /// Work that takes `nanoseconds` of the clock.
    inline auto
    Taking(std::int64_t nanoseconds)
    {
        return [nanoseconds] {
            ManualClock::Advance(nanoseconds);
        };
    }
} // namespace BenchmarkFakes
