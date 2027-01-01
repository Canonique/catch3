// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark.hpp>
#include <Progmasoft/Catch3/Matchers/Matchers.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "BenchmarkFakes.hpp"

using BenchmarkFakes::FakeSystem;
using BenchmarkFakes::ManualClock;
using BenchmarkFakes::Taking;
using Canonique::Catch3::Bench;
using Canonique::Catch3::BenchMeter;
using Canonique::Catch3::Counter;
using Canonique::Catch3::CounterScope;
using Canonique::Catch3::CounterStatus;

// A body of threads() makes no assertion: it records, and the test case checks
// after the run.

namespace
{
    /// Thread n takes (n + 1) * 10 ns for each iteration, and all of them start
    /// their loops at the same time of their clocks.
    void
    UnevenWork(BenchMeter &meter)
    {
        const auto each
            = static_cast<std::int64_t>(10 * (meter.threadIndex() + 1));
        ManualClock::Set(1000);
        meter.measure(Taking(each));
    }
} // namespace

TEST_CASE("threads() measures each number of threads and how it scales",
          "[canonique][benchmark][threads]")
{
    FakeSystem system;

    const auto report = Bench("scaling", system)
                            .epochs(3)
                            .iterations(5)
                            .threads({ 1, 2, 4 })
                            .run(UnevenWork);

    REQUIRE(report.cells.size() == 3);
    const std::vector<std::size_t> threads{ 1, 2, 4 };
    const std::vector<double> means{ 10.0, 15.0, 25.0 };
    const std::vector<double> efficiencies{ 1.0, 0.5, 0.25 };
    for (std::size_t index = 0; index < 3; ++index)
    {
        const auto &cell = report.cells[index];
        CHECK(cell.threads == threads[index]);
        const auto &result = cell.results.at(0);
        CHECK(result.totalIterations == 3 * 5 * threads[index]);
        CHECK(result.samples == std::vector<double>(3, means[index]));
        REQUIRE(result.threadSummaries.size() == threads[index]);
        CHECK(result.threadSummaries.back().median
              == 10.0 * static_cast<double>(threads[index]));
        // All threads are done when the slowest is.
        CHECK(result.iterationsPerSecond == 1e8);
        CHECK(result.scalingEfficiency == efficiencies[index]);
        CHECK(result.scalingReason.empty());
    }
}

TEST_CASE("Without a run of 1 thread there is no scaling efficiency",
          "[canonique][benchmark][threads]")
{
    FakeSystem system;
    Bench bench("scaling", system);
    bench.epochs(1).iterations(1);

    SECTION("only more threads")
    {
        const auto report = bench.threads({ 2 }).run(UnevenWork);
        const auto &result = report.cells.at(0).results.at(0);
        CHECK_FALSE(result.scalingEfficiency);
        CHECK(result.scalingReason == "there is no run with 1 thread");
    }

    SECTION("no threads() at all")
    {
        const auto report = bench.run(Taking(10));
        const auto &result = report.cells.at(0).results.at(0);
        CHECK_FALSE(report.cells.at(0).threads);
        CHECK_FALSE(result.scalingEfficiency);
        CHECK(result.scalingReason == "threads() was not asked");
        CHECK(result.threadSummaries.empty());
    }
}

TEST_CASE("threads() refuses no threads", "[canonique][benchmark][threads]")
{
    Bench bench("none");

    CHECK_THROWS_AS(bench.threads({ 0 }), std::invalid_argument);
    CHECK_THROWS_AS(bench.threads({ 2, 0 }), std::invalid_argument);
    CHECK_THROWS_AS(bench.threads({}), std::invalid_argument);
    CHECK_THROWS_AS(bench.threads({ 100000 }), std::invalid_argument);
}

TEST_CASE("Every thread has its state ready before any of them works",
          "[canonique][benchmark][threads]")
{
    constexpr std::size_t kThreads = 4;
    constexpr int kIterations = 16;
    constexpr int kEpochs = 20;
    FakeSystem system;
    std::atomic<int> built{ 0 };
    std::atomic<int> early{ 0 };
    std::mutex mutex;
    std::set<std::thread::id> ids;
    std::set<std::pair<std::size_t, std::size_t>> seen;

    Bench("together", system)
        .epochs(kEpochs)
        .iterations(kIterations)
        .threads({ kThreads })
        .run([&](BenchMeter &meter) {
            {
                const std::scoped_lock lock(mutex);
                ids.insert(std::this_thread::get_id());
                seen.emplace(meter.threadIndex(), meter.threadCount());
            }
            meter.measure(
                [&] {
                    return built.fetch_add(1)
                           / (kIterations * static_cast<int>(kThreads));
                },
                [&](int &epoch) {
                    if (built.load() < (epoch + 1) * kIterations
                                           * static_cast<int>(kThreads))
                    {
                        ++early;
                    }
                });
        });

    CHECK(built == kEpochs * kIterations * static_cast<int>(kThreads));
    CHECK(early == 0);
    CHECK(ids.size() == kThreads);
    CHECK(ids.count(std::this_thread::get_id()) == 0);
    CHECK(seen
          == std::set<std::pair<std::size_t, std::size_t>>{ { 0, 4 },
                                                            { 1, 4 },
                                                            { 2, 4 },
                                                            { 3, 4 } });
}

TEST_CASE("No thread tears down while another still works",
          "[canonique][benchmark][threads]")
{
    constexpr int kThreads = 3;
    constexpr int kIterations = 2;
    FakeSystem system;
    std::atomic<int> worked{ 0 };
    std::atomic<int> early{ 0 };

    Bench("finish", system)
        .epochs(2)
        .iterations(kIterations)
        .threads({ kThreads })
        .run([&](BenchMeter &meter) {
            const int before = worked.load() / (kThreads * kIterations);
            meter.measure(
                [&, before] {
                    return (before + 1) * kThreads * kIterations;
                },
                [&](int &) {
                    if (meter.threadIndex() == 0)
                    {
                        std::this_thread::sleep_for(
                            std::chrono::milliseconds(10));
                    }
                    ++worked;
                },
                [&](const int &all) {
                    if (worked.load() < all)
                    {
                        ++early;
                    }
                });
        });

    CHECK(worked == 2 * kThreads * kIterations);
    CHECK(early == 0);
}

TEST_CASE("What a thread throws leaves run, and no thread is left waiting",
          "[canonique][benchmark][threads]")
{
    constexpr std::size_t kThreads = 4;
    FakeSystem system;
    std::atomic<int> built{ 0 };
    std::atomic<int> tornDown{ 0 };
    std::atomic<int> worked{ 0 };
    const auto run = [&](const std::string &failing) {
        return Bench("failing", system)
            .epochs(1)
            .iterations(2)
            .threads({ kThreads })
            .run([&, failing](BenchMeter &meter) {
                const bool bad = meter.threadIndex() % 2 == 1;
                const auto fail = [&](const char *where) {
                    if (bad && failing == where)
                    {
                        throw std::runtime_error(
                            failing + " on thread "
                            + std::to_string(meter.threadIndex()));
                    }
                };
                fail("body");
                if (bad && failing == "nothing")
                {
                    return;
                }
                meter.measure(
                    [&] {
                        fail("setup");
                        return ++built;
                    },
                    [&](int &) {
                        fail("work");
                        ++worked;
                    },
                    [&](int &) {
                        ++tornDown;
                        fail("teardown");
                    });
            });
    };

    SECTION("before measuring: the others do not work")
    {
        for (const auto *where : { "body", "setup" })
        {
            CHECK_THROWS_WITH(run(where), std::string(where) + " on thread 1");
        }
        CHECK(worked == 0);
        CHECK(tornDown == built);
    }

    SECTION("work")
    {
        CHECK_THROWS_WITH(run("work"), "work on thread 1");
        CHECK(worked == 4);
        CHECK(tornDown == 8);
    }

    SECTION("teardown")
    {
        CHECK_THROWS_WITH(run("teardown"), "teardown on thread 1");
        CHECK(worked == 8);
        CHECK(tornDown == 8);
    }

    SECTION("a thread that measures nothing")
    {
        CHECK_THROWS_AS(run("nothing"), std::logic_error);
        CHECK(worked == 4);
    }
}

TEST_CASE("Each thread counts for itself", "[canonique][benchmark][threads]")
{
    FakeSystem system;
    system.counters.Count(Counter::kCycles, 400);
    system.counters.Count(Counter::kInstructions, 1200);
    system.counters.Count(Counter::kPageFaults, 8, CounterScope::kProcess);
    Bench bench("counted", system);
    bench.epochs(2).iterations(4);

    SECTION("1 thread reads a total of the process as its own")
    {
        const auto report = bench.threads({ 1 }).run(Taking(10));
        const auto &result = report.cells.at(0).results.at(0);
        CHECK(system.opened == 1);
        CHECK(result.Of(Counter::kPageFaults).perIteration == 2.0);
        CHECK(result.instructionsPerCycle == 3.0);
    }

    SECTION("several threads cannot share a total of the process")
    {
        const auto report = bench.threads({ 3 }).run(Taking(10));
        const auto &result = report.cells.at(0).results.at(0);
        // Opened once for each thread, not once for each epoch.
        CHECK(system.opened == 3);
        const auto &cycles = result.Of(Counter::kCycles);
        CHECK(cycles.perIteration == 100.0);
        CHECK(cycles.countedLoops == 6);
        CHECK(result.instructionsPerCycle == 3.0);
        const auto &faults = result.Of(Counter::kPageFaults);
        CHECK_FALSE(faults.perIteration);
        CHECK(faults.status == CounterStatus::kUnsupported);
        CHECK(faults.reason
              == "counted for the whole process, which the threads share");
        const auto &missing = result.Of(Counter::kBranchMisses);
        CHECK_FALSE(missing.perIteration);
        CHECK(missing.status == CounterStatus::kUnsupported);
        CHECK_FALSE(missing.reason.empty());
    }

    SECTION("counters switched off are not opened")
    {
        const auto report = bench.counters(false).threads({ 2 }).run(Taking(1));
        const auto &result = report.cells.at(0).results.at(0);
        CHECK(system.opened == 0);
        CHECK_FALSE(result.Of(Counter::kCycles).perIteration);
        CHECK(result.Of(Counter::kCycles).reason
              == "counters are switched off");
        CHECK_FALSE(result.instructionsPerCycle);
    }
}

TEST_CASE("Threads on the real clock finish", "[canonique][benchmark][threads]")
{
    std::atomic<std::uint64_t> total{ 0 };

    const auto report = Bench("real threads")
                            .epochs(3)
                            .iterations(100)
                            .threads({ 1, 3 })
                            .run([&] {
                                total.fetch_add(1, std::memory_order_relaxed);
                            });

    CHECK(total == 3 * 100 * (1 + 3));
    REQUIRE(report.cells.size() == 2);
    CHECK(report.cells[1].results.at(0).totalIterations == 900);
}
