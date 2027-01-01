// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark.hpp>
#include <Progmasoft/Catch3/Matchers/Matchers.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "BenchmarkFakes.hpp"

using BenchmarkFakes::FakeSystem;
using BenchmarkFakes::ManualClock;
using BenchmarkFakes::Taking;
using Canonique::Catch3::Bench;
using Canonique::Catch3::BenchMeter;

namespace
{
    /// What happened to the states of an epoch.
    struct Log
    {
        int built = 0;
        int worked = 0;
        int tornDown = 0;
        int destroyed = 0;
        std::vector<std::string> events;
    };

    /// A state that cannot be copied or moved. Making, tearing down and
    /// destroying it all take time, which no sample may hold.
    class Tracked
    {
    public:
        Tracked(Log &log, int number)
            : log_(&log)
            , number_(number)
        {
            ++log_->built;
            log_->events.push_back("build " + std::to_string(number_));
            ManualClock::Advance(1000);
        }

        Tracked(const Tracked &) = delete;
        Tracked &
        operator=(const Tracked &) = delete;
        Tracked(Tracked &&) = delete;
        Tracked &
        operator=(Tracked &&) = delete;

        ~Tracked()
        {
            ++log_->destroyed;
            log_->events.push_back("destroy " + std::to_string(number_));
            ManualClock::Advance(1000);
        }

        void
        Work()
        {
            ++log_->worked;
            log_->events.push_back("work " + std::to_string(number_));
            ManualClock::Advance(5);
        }

        void
        TearDown()
        {
            ++log_->tornDown;
            log_->events.push_back("teardown " + std::to_string(number_));
            ManualClock::Advance(1000);
        }

    private:
        Log *log_;
        int number_;
    };

    constexpr std::size_t kAlignment = 256;

    struct alignas(kAlignment) OverAligned
    {
        explicit OverAligned(int start)
            : value(start)
            , rest{}
        {}

        OverAligned(const OverAligned &) = delete;
        OverAligned &
        operator=(const OverAligned &) = delete;
        OverAligned(OverAligned &&) = delete;
        OverAligned &
        operator=(OverAligned &&) = delete;
        ~OverAligned() = default;

        int value;
        char rest[kAlignment - sizeof(int)];
    };

    struct Aggregate
    {
        int first;
        int second;
    };

    /// One epoch of `body` with `iterations` iterations.
    template<typename Body>
    Canonique::Catch3::BenchReport
    OneEpoch(FakeSystem &system, std::uint64_t iterations, Body &&body)
    {
        return Bench("meter", system)
            .epochs(1)
            .iterations(iterations)
            .run(body);
    }
} // namespace

TEST_CASE("The timed loop holds the work and nothing else",
          "[canonique][benchmark][meter]")
{
    FakeSystem system;
    Log log;
    int number = 0;

    const auto report = OneEpoch(system, 3, [&](BenchMeter &meter) {
        ManualClock::Advance(7000);
        meter.measure(
            [&] {
                return Tracked(log, number++);
            },
            [](Tracked &state) {
                state.Work();
            },
            [](Tracked &state) {
                state.TearDown();
            });
        ManualClock::Advance(9000);
    });

    // Each work takes 5 ns; everything else takes thousands.
    CHECK(report.cells.at(0).results.at(0).samples
          == std::vector<double>{ 5.0 });
    CHECK(log.events
          == std::vector<std::string>{ "build 0",
                                       "build 1",
                                       "build 2",
                                       "work 0",
                                       "work 1",
                                       "work 2",
                                       "teardown 2",
                                       "teardown 1",
                                       "teardown 0",
                                       "destroy 2",
                                       "destroy 1",
                                       "destroy 0" });
}

TEST_CASE("construct builds one object for each iteration",
          "[canonique][benchmark][meter]")
{
    FakeSystem system;

    SECTION("objects that are over-aligned and cannot be copied or moved")
    {
        int aligned = 0;
        std::vector<const OverAligned *> seen;
        OneEpoch(system, 5, [&](BenchMeter &meter) {
            seen.clear();
            meter.construct<OverAligned>(41).measure([&](OverAligned &object) {
                aligned
                    += reinterpret_cast<std::uintptr_t>(&object) % kAlignment
                               == 0
                           ? 1
                           : 0;
                ++object.value;
                seen.push_back(&object);
                CHECK(object.value == 42);
            });
        });
        CHECK(aligned == 5);
        REQUIRE(seen.size() == 5);
        CHECK(seen[0] != seen[1]);
    }

    SECTION("from arguments that are copied, also by braces")
    {
        std::vector<std::size_t> sizes;
        int sum = 0;
        OneEpoch(system, 2, [&](BenchMeter &meter) {
            meter.construct<std::vector<int>>(10U, 3).measure(
                [&](std::vector<int> &values) {
                    sizes.push_back(values.size());
                    values.clear();
                });
        });
        OneEpoch(system, 2, [&](BenchMeter &meter) {
            meter.construct<Aggregate>(2, 3).measure([&](Aggregate &pair) {
                sum += pair.first * pair.second;
            });
        });
        CHECK(sizes == std::vector<std::size_t>{ 10, 10 });
        CHECK(sum == 12);
    }

    SECTION("with a teardown after the loop")
    {
        Log log;
        OneEpoch(system, 2, [&](BenchMeter &meter) {
            meter.construct<Tracked>(std::ref(log), 7)
                .measure(
                    [](Tracked &state) {
                        state.Work();
                    },
                    [](Tracked &state) {
                        state.TearDown();
                    });
        });
        CHECK(log.built == 2);
        CHECK(log.tornDown == 2);
        CHECK(log.destroyed == 2);
    }
}

TEST_CASE("Work may return nothing, a value or a value that moves only",
          "[canonique][benchmark][meter]")
{
    FakeSystem system;
    int calls = 0;

    OneEpoch(system, 4, [&] {
        ++calls;
    });
    OneEpoch(system, 4, [&] {
        return ++calls;
    });
    OneEpoch(system, 4, [&] {
        return std::make_unique<int>(++calls);
    });
    OneEpoch(system, 4, [&](BenchMeter &meter) {
        meter.measure(
            [] {
                return std::make_unique<int>(1);
            },
            [&](std::unique_ptr<int> &state) {
                return calls += *state;
            });
    });

    CHECK(calls == 16);
}

TEST_CASE("What setup, work or teardown throw leaves run, after the states "
          "are released",
          "[canonique][benchmark][meter]")
{
    FakeSystem system;
    Log log;
    int number = 0;
    const auto run = [&](int setupFails, int workFails, int teardownFails) {
        return OneEpoch(system, 4, [&](BenchMeter &meter) {
            meter.measure(
                [&] {
                    if (number == setupFails)
                    {
                        throw std::runtime_error("setup");
                    }
                    return Tracked(log, number++);
                },
                [&](Tracked &state) {
                    state.Work();
                    if (log.worked == workFails)
                    {
                        throw std::runtime_error("work");
                    }
                },
                [&](Tracked &state) {
                    state.TearDown();
                    if (log.tornDown >= teardownFails)
                    {
                        throw std::runtime_error(
                            "teardown " + std::to_string(log.tornDown));
                    }
                });
        });
    };
    constexpr int kNever = 100;

    SECTION("setup")
    {
        CHECK_THROWS_WITH(run(2, kNever, kNever), "setup");
        CHECK(log.built == 2);
        CHECK(log.worked == 0);
        CHECK(log.tornDown == 2);
        CHECK(log.destroyed == 2);
    }

    SECTION("work")
    {
        CHECK_THROWS_WITH(run(kNever, 2, kNever), "work");
        CHECK(log.worked == 2);
        CHECK(log.tornDown == 4);
        CHECK(log.destroyed == 4);
    }

    SECTION("teardown: the first failure, once every state is torn down")
    {
        CHECK_THROWS_WITH(run(kNever, kNever, 2), "teardown 2");
        CHECK(log.tornDown == 4);
        CHECK(log.destroyed == 4);
    }

    SECTION("work and then teardown: that of work")
    {
        CHECK_THROWS_WITH(run(kNever, 1, 1), "work");
        CHECK(log.tornDown == 4);
        CHECK(log.destroyed == 4);
    }
}

TEST_CASE("A body has to measure once", "[canonique][benchmark][meter]")
{
    FakeSystem system;
    int calls = 0;

    CHECK_THROWS_AS(OneEpoch(system,
                             1,
                             [](BenchMeter &) {
                             }),
                    std::logic_error);
    CHECK_THROWS_AS(OneEpoch(system,
                             1,
                             [](BenchMeter &meter) {
                                 static_cast<void>(meter.construct<int>(1));
                             }),
                    std::logic_error);
    CHECK_THROWS_AS(OneEpoch(system,
                             1,
                             [&](BenchMeter &meter) {
                                 meter.measure([&] {
                                     ++calls;
                                 });
                                 meter.measure([&] {
                                     ++calls;
                                 });
                             }),
                    std::logic_error);
    CHECK(calls == 1);
    // Catching what the work threw does not make a measurement.
    CHECK_THROWS_AS(OneEpoch(system,
                             1,
                             [](BenchMeter &meter) {
                                 try
                                 {
                                     meter.measure([] {
                                         throw std::runtime_error("work");
                                     });
                                 }
                                 catch (const std::runtime_error &)
                                 {}
                             }),
                    std::logic_error);
}

TEST_CASE("States that cannot fit in memory are refused",
          "[canonique][benchmark][meter]")
{
    struct Big
    {
        char bytes[64];
    };

    FakeSystem system;

    CHECK_THROWS_AS(OneEpoch(system,
                             ~std::uint64_t{ 0 } / 2U,
                             [](BenchMeter &meter) {
                                 meter.construct<Big>().measure([](Big &) {
                                 });
                             }),
                    std::length_error);
}

TEST_CASE("A function can be the work", "[canonique][benchmark][meter]")
{
    struct Local
    {
        static int
        Work()
        {
            ManualClock::Advance(3);
            return 1;
        }
    };

    FakeSystem system;
    Bench bench("function", system);
    bench.epochs(2).iterations(2);

    const auto first = bench.run(Local::Work);
    const auto second = bench.run(&Local::Work);
    const auto third = bench.run(Taking(4));

    CHECK(first.cells.at(0).results.at(0).summary.median == 3.0);
    CHECK(second.cells.at(0).results.at(0).summary.median == 3.0);
    CHECK(third.cells.at(0).results.at(0).summary.median == 4.0);
}
