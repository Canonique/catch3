// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// What a meter does outside of its timed loop, and what a run takes from the
// machine unless a test stands in for it.

#include <Canonique/Catch3/Benchmark/Meter.hpp>
#include <Progmasoft/Catch3/Interfaces/IResultCapture.hpp>
#include <Progmasoft/Catch3/Internal/AssertionHandler.hpp>
#include <Progmasoft/Catch3/Internal/Context.hpp>
#include <Progmasoft/Catch3/Internal/Enforce.hpp>
#include <Progmasoft/Catch3/Internal/SourceLineInfo.hpp>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

#include "BenchmarkEngine.hpp"

namespace Canonique::Catch3
{
    namespace Detail
    {
        void
        ThrowBenchBatchTooLarge()
        {
            Catch::throw_exception(std::length_error(
                "the states of one epoch do not fit in memory; lower "
                "iterations()"));
        }

        BenchRunnable::~BenchRunnable() = default;

        BenchSystem::~BenchSystem() = default;

        void
        BenchSystem::Seed(std::uint64_t seed) noexcept
        {
            random_ = BenchmarkRandom(seed);
        }

        std::uint64_t
        BenchSystem::Below(std::uint64_t bound) noexcept
        {
            return random_.Below(bound);
        }

        std::optional<ClockCalibration>
        BenchSystem::Calibration()
        {
            return std::nullopt;
        }

        std::unique_ptr<ThreadCounters>
        BenchSystem::OpenCounters()
        {
            return std::make_unique<ThreadCounters>();
        }

        BenchmarkClock &
        SteadyBenchSystem::Clock() noexcept
        {
            return clock_;
        }

        void
        BenchSystem::Report(const BenchLine &line,
                            bool passed,
                            std::string message)
        {
            const auto *capture = Catch::getCurrentContext().getResultCapture();
            if (capture == nullptr || capture->getCurrentTestName().empty())
            {
                return;
            }
            Catch::AssertionHandler handler(
                "BENCHMARK budget",
                Catch::SourceLineInfo(line.file,
                                      static_cast<std::size_t>(line.line)),
                Catch::StringRef(),
                Catch::ResultDisposition::ContinueOnFailure);
            handler.handleMessage(passed ? Catch::ResultWas::Ok
                                         : Catch::ResultWas::ExplicitFailure,
                                  std::move(message));
            handler.complete();
        }

        void
        BenchBarrier::Wait() noexcept
        {
            constexpr std::uint32_t kSpinsBeforeYield = 1000;
            const std::uint64_t round = round_.load(std::memory_order_acquire);
            if (waiting_.fetch_add(1, std::memory_order_acq_rel) + 1U == count_)
            {
                waiting_.store(0, std::memory_order_relaxed);
                round_.store(round + 1U, std::memory_order_release);
                return;
            }
            std::uint32_t spins = 0;
            while (round_.load(std::memory_order_acquire) == round)
            {
                if (spins < kSpinsBeforeYield)
                {
                    ++spins;
                }
                else
                {
                    std::this_thread::yield();
                }
            }
        }

        void
        BenchFinish::Wait() noexcept
        {
            std::unique_lock<std::mutex> lock(mutex_);
            const std::uint64_t round = round_;
            if (++waiting_ == count_)
            {
                waiting_ = 0;
                ++round_;
                lock.unlock();
                all_.notify_all();
                return;
            }
            all_.wait(lock, [this, round] {
                return round_ != round;
            });
        }
    } // namespace Detail

    std::int64_t
    BenchMeter::argument(std::size_t index) const
    {
        const auto &all = arguments();
        if (index >= all.size())
        {
            Catch::throw_exception(std::out_of_range(
                "the benchmark has no parameter " + std::to_string(index)));
        }
        return all[index];
    }

    void
    BenchMeter::Claim()
    {
        if (std::exchange(context_->claimed, true))
        {
            Catch::throw_logic_error(
                "a benchmark body called measure() twice; it measures once "
                "each time it is called");
        }
    }

    bool
    BenchMeter::Enter() noexcept
    {
        Detail::BenchContext &context = *context_;
        if (context.barrier != nullptr)
        {
            context.arrived = true;
            context.barrier->Wait();
            if (context.abandoned != nullptr
                && context.abandoned->load(std::memory_order_acquire))
            {
                return false;
            }
        }
        // After the wait, so that the counters do not count it.
        if (context.counters != nullptr)
        {
            context.counters->Start();
        }
        return true;
    }

    void
    BenchMeter::Leave(std::int64_t start, std::int64_t end) noexcept
    {
        Detail::BenchContext &context = *context_;
        if (context.counters != nullptr)
        {
            context.epoch.counters = context.counters->Stop();
        }
        context.epoch.start = start;
        context.epoch.end = end;
        context.epoch.measured = true;
        if (context.finish != nullptr)
        {
            context.finished = true;
            context.finish->Wait();
        }
    }
} // namespace Canonique::Catch3
