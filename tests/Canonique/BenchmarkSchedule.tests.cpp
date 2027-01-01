// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "BenchmarkFakes.hpp"

using BenchmarkFakes::FakeSystem;
using BenchmarkFakes::ManualClock;
using BenchmarkFakes::Taking;
using Canonique::Catch3::Bench;
using Canonique::Catch3::BenchGroup;
using Canonique::Catch3::BenchMeter;
using Canonique::Catch3::BenchStopReason;
using Canonique::Catch3::Detail::ShuffleBenchOrder;
using std::chrono::nanoseconds;

namespace
{
    /// A group of three that writes the order of its epochs into `order`. Each
    /// epoch takes 10 ns, so a warm-up of n ns runs n / 30 rounds, rounded up.
    std::string
    OrderOf(std::uint64_t seed,
            std::size_t epochs,
            nanoseconds warmup = nanoseconds(0))
    {
        FakeSystem system;
        std::string order;
        const auto mark = [&order](char name) {
            return [&order, name](BenchMeter &meter) {
                order += name;
                meter.measure(Taking(10));
            };
        };
        BenchGroup("order", system)
            .epochs(epochs)
            .iterations(1)
            .seed(seed)
            .warmup(warmup)
            .baseline("a", mark('a'))
            .candidate("b", mark('b'))
            .candidate("c", mark('c'))
            .run();
        return order;
    }

    /// The iterations the body was called with.
    struct Calls
    {
        std::vector<std::uint64_t> iterations;
    };

    auto
    Recording(Calls &calls, std::int64_t each)
    {
        return [&calls, each](BenchMeter &meter) {
            calls.iterations.push_back(meter.iterations());
            meter.measure(Taking(each));
        };
    }
} // namespace

TEST_CASE("The order of a round is a shuffle of the candidates",
          "[canonique][benchmark][schedule]")
{
    FakeSystem system;
    // Fisher and Yates from the back: index 3 swaps with 1, 2 with 0, 1 with 1.
    system.draws = { 1, 0, 1 };
    std::vector<std::size_t> order(4);

    ShuffleBenchOrder(order, system);

    CHECK(order == std::vector<std::size_t>{ 2, 3, 0, 1 });
    CHECK(system.bounds == std::vector<std::uint64_t>{ 4, 3, 2 });
}

TEST_CASE("Every round runs every candidate once, in an order of its own",
          "[canonique][benchmark][schedule]")
{
    constexpr std::size_t kEpochs = 30;
    const std::string order = OrderOf(1, kEpochs);

    REQUIRE(order.size() == 3 * kEpochs);
    std::vector<std::string> rounds;
    for (std::size_t round = 0; round < kEpochs; ++round)
    {
        std::string one = order.substr(3 * round, 3);
        rounds.push_back(one);
        std::sort(one.begin(), one.end());
        CHECK(one == "abc");
    }
    // The candidates take turns; they do not always come in the same order.
    CHECK(std::count(rounds.begin(), rounds.end(), rounds.front())
          < static_cast<std::ptrdiff_t>(kEpochs));

    CHECK(OrderOf(1, kEpochs) == order);
    CHECK(OrderOf(2, kEpochs) != order);
}

TEST_CASE("The length of the warm-up does not change the measured order",
          "[canonique][benchmark][schedule]")
{
    constexpr std::size_t kEpochs = 12;
    const std::string without = OrderOf(7, kEpochs);

    for (const auto warmup : { 30, 300, 990 })
    {
        const std::string order = OrderOf(7, kEpochs, nanoseconds(warmup));
        REQUIRE(order.size() > without.size());
        CHECK(order.substr(order.size() - without.size()) == without);
    }
}

TEST_CASE("The order comes from the random numbers of the system",
          "[canonique][benchmark][schedule]")
{
    FakeSystem system;
    // Each round of two draws once: 0 swaps the two, 1 leaves them.
    system.draws = { 0, 1, 0 };
    std::string order;
    const auto mark = [&order](char name) {
        return [&order, name] {
            order += name;
        };
    };

    BenchGroup("order", system)
        .epochs(3)
        .iterations(1)
        .baseline("a", mark('a'))
        .candidate("b", mark('b'))
        .run();

    CHECK(order == "baabba");
}

TEST_CASE("The iterations of an epoch are found from the time it takes",
          "[canonique][benchmark][schedule]")
{
    FakeSystem system;
    Calls calls;
    Bench bench("find", system);
    bench.epochs(2).epochTime(nanoseconds(1000));

    const auto report = bench.run(Recording(calls, 10));

    // 1 and 10 iterations are too short, 100 take the time asked for.
    CHECK(calls.iterations
          == std::vector<std::uint64_t>{ 1, 10, 100, 100, 100 });
    const auto &result = report.cells.at(0).results.at(0);
    CHECK(result.iterations == 100);
    CHECK(result.totalIterations == 200);
    CHECK(result.samples == std::vector<double>{ 10.0, 10.0 });
}

TEST_CASE("The search grows by 2 to 10 times",
          "[canonique][benchmark][schedule]")
{
    FakeSystem system;
    Calls calls;

    // 400 of 1000 ns: 1.2 times the target would be 3 times as many.
    Bench("grow", system)
        .epochs(1)
        .epochTime(nanoseconds(1000))
        .run(Recording(calls, 400));

    CHECK(calls.iterations == std::vector<std::uint64_t>{ 1, 3, 3 });
}

TEST_CASE("The clock sets the shortest epoch",
          "[canonique][benchmark][schedule]")
{
    FakeSystem system;
    system.calibration.resolution = 2000.0;
    Calls calls;

    // 1000 steps of the clock are 2 ms, above the usual 1 ms.
    Bench("coarse", system).epochs(1).run(Recording(calls, 500000));

    CHECK(calls.iterations == std::vector<std::uint64_t>{ 1, 5, 5 });
}

TEST_CASE("States built ahead limit the iterations of an epoch",
          "[canonique][benchmark][schedule]")
{
    FakeSystem system;
    std::vector<std::uint64_t> seen;
    const auto body = [&seen](BenchMeter &meter) {
        seen.push_back(meter.iterations());
        // The work takes no time, so no number of them would be enough.
        meter.construct<int>(0).measure([](int &) {
        });
    };

    Bench("batch", system).epochs(1).maximumBatch(64).run(body);
    CHECK(seen == std::vector<std::uint64_t>{ 1, 10, 64, 64 });

    seen.clear();
    Bench("one", system).epochs(1).maximumBatch(1).run(body);
    CHECK(seen == std::vector<std::uint64_t>{ 1, 1 });

    // A number that was given stands.
    seen.clear();
    Bench("fixed", system).epochs(1).maximumBatch(2).iterations(9).run(body);
    CHECK(seen == std::vector<std::uint64_t>{ 9 });
}

TEST_CASE("A cell ends for one of five reasons",
          "[canonique][benchmark][schedule]")
{
    FakeSystem system;
    Bench bench("stop", system);
    bench.iterations(1);

    SECTION("the epochs asked for, whatever the time")
    {
        bench.epochs(3).maxTime(nanoseconds(1));
        const auto cell = bench.run(Taking(1000)).cells.at(0);
        CHECK(cell.stopReason == BenchStopReason::kEpochs);
        CHECK(cell.epochs == 3);
    }

    SECTION("a precise median, after at least 20 epochs")
    {
        bench.minTime(nanoseconds(0));
        const auto cell = bench.run(Taking(1000)).cells.at(0);
        CHECK(cell.stopReason == BenchStopReason::kPrecision);
        CHECK(cell.epochs == 20);
    }

    SECTION("a precise median, after the minimum time")
    {
        bench.minTime(nanoseconds(25000));
        const auto cell = bench.run(Taking(1000)).cells.at(0);
        CHECK(cell.stopReason == BenchStopReason::kPrecision);
        // It looks every 10 epochs.
        CHECK(cell.epochs == 30);
    }

    SECTION("the minimum time, when no precision is asked")
    {
        bench.minTime(nanoseconds(25000)).precision(0.0);
        const auto cell = bench.run(Taking(1000)).cells.at(0);
        CHECK(cell.stopReason == BenchStopReason::kMinimumTime);
        CHECK(cell.epochs == 25);
    }

    SECTION("the maximum time, before anything else was reached")
    {
        bench.maxTime(nanoseconds(5000));
        const auto cell = bench.run(Taking(1000)).cells.at(0);
        CHECK(cell.stopReason == BenchStopReason::kMaximumTime);
        CHECK(cell.epochs == 5);
    }

    SECTION("1000 epochs")
    {
        bench.minTime(std::chrono::seconds(1));
        const auto cell = bench.run(Taking(10)).cells.at(0);
        CHECK(cell.stopReason == BenchStopReason::kMaximumEpochs);
        CHECK(cell.epochs == 1000);
    }
}

TEST_CASE("An unsteady median runs on until the maximum time",
          "[canonique][benchmark][schedule]")
{
    FakeSystem system;
    int calls = 0;

    const auto cell
        = Bench("unsteady", system)
              .iterations(1)
              .minTime(nanoseconds(0))
              .maxTime(nanoseconds(16500))
              .precision(0.01)
              .run([&] {
                  ManualClock::Advance(++calls % 2 == 0 ? 100 : 1000);
              })
              .cells.at(0);

    CHECK(cell.stopReason == BenchStopReason::kMaximumTime);
    CHECK(cell.epochs == 30);
}

TEST_CASE("The warm-up runs rounds that are not kept",
          "[canonique][benchmark][schedule]")
{
    FakeSystem system;
    int calls = 0;

    const auto report = Bench("warm", system)
                            .iterations(1)
                            .epochs(2)
                            .warmup(nanoseconds(5000))
                            .run([&] {
                                ++calls;
                                ManualClock::Advance(1000);
                            });

    CHECK(calls == 7);
    CHECK(report.cells.at(0).results.at(0).samples.size() == 2);
}
