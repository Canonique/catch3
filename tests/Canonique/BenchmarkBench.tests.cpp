// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark.hpp>
#include <Progmasoft/Catch3/Interfaces/IRegistryHub.hpp>
#include <Progmasoft/Catch3/Interfaces/ITestCaseRegistry.hpp>
#include <Progmasoft/Catch3/Matchers/Matchers.hpp>
#include <Progmasoft/Catch3/TestCaseInfo.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include "BenchmarkFakes.hpp"

using BenchmarkFakes::FakeSystem;
using BenchmarkFakes::ManualClock;
using BenchmarkFakes::Taking;
using Canonique::Catch3::Bench;
using Canonique::Catch3::BenchBudgetStatus;
using Canonique::Catch3::BenchGroup;
using Canonique::Catch3::BenchMeter;
using Canonique::Catch3::BenchTimeStatus;
using Canonique::Catch3::BenchType;
using Canonique::Catch3::BenchUnit;
using Canonique::Catch3::ComparisonVerdict;
using Canonique::Catch3::Detail::BenchTypeName;
using std::chrono::nanoseconds;

namespace
{
    /// The parameters of every cell of a run that was given some.
    std::vector<std::vector<std::int64_t>>
    ArgumentsOf(const Canonique::Catch3::BenchReport &report)
    {
        std::vector<std::vector<std::int64_t>> all;
        all.reserve(report.cells.size());
        for (const auto &cell : report.cells)
        {
            all.push_back(cell.arguments);
        }
        return all;
    }
} // namespace

TEST_CASE("A group compares its candidates with the baseline",
          "[canonique][benchmark][group]")
{
    FakeSystem system;

    const auto report = BenchGroup("compare", system)
                            .iterations(10)
                            .epochs(20)
                            .candidate("slower", Taking(200))
                            .baseline("base", Taking(100))
                            .candidate("faster", Taking(50))
                            .candidate("same", Taking(100))
                            .run();

    REQUIRE(report.cells.size() == 1);
    const auto &cell = report.cells[0];
    REQUIRE(cell.results.size() == 4);
    // In the order they were added.
    CHECK(cell.results[0].name == "slower");
    CHECK(cell.results[1].baseline);
    CHECK_FALSE(cell.results[1].comparison);
    CHECK(cell.results[1].comparisonReason == "it is the baseline");
    REQUIRE(cell.Find("slower")->comparison);
    CHECK(cell.Find("slower")->comparison->verdict
          == ComparisonVerdict::kSlower);
    REQUIRE(cell.Find("faster")->comparison);
    CHECK(cell.Find("faster")->comparison->verdict
          == ComparisonVerdict::kFaster);
    REQUIRE(cell.Find("same")->comparison);
    CHECK(cell.Find("same")->comparison->verdict
          == ComparisonVerdict::kEquivalent);
    CHECK(cell.Find("nothing") == nullptr);
    CHECK(report.name == "compare");
    CHECK(report.Passed());
}

TEST_CASE("What cannot be compared says why", "[canonique][benchmark][group]")
{
    FakeSystem system;

    SECTION("no baseline")
    {
        const auto report = BenchGroup("alone", system)
                                .iterations(1)
                                .epochs(2)
                                .candidate("a", Taking(1))
                                .candidate("b", Taking(2))
                                .run();
        for (const auto &result : report.cells.at(0).results)
        {
            CHECK_FALSE(result.comparison);
            CHECK(result.comparisonReason == "the group has no baseline");
        }
    }

    SECTION("no group")
    {
        const auto report
            = Bench("one", system).iterations(1).epochs(2).run(Taking(1));
        CHECK(report.cells.at(0).results.at(0).comparisonReason
              == "the benchmark is in no group");
    }

    SECTION("no time for the baseline or the candidate")
    {
        const auto report = BenchGroup("empty", system)
                                .iterations(1)
                                .epochs(2)
                                .baseline("nothing", Taking(0))
                                .candidate("work", Taking(5))
                                .run();
        const auto &cell = report.cells.at(0);
        const auto &nothing = cell.results[0];
        CHECK(nothing.timeStatus == BenchTimeStatus::kWithinOverhead);
        CHECK_FALSE(nothing.nanosecondsPerIteration);
        CHECK_FALSE(nothing.iterationsPerSecond);
        CHECK_FALSE(nothing.throughputReason.empty());
        CHECK_FALSE(cell.results[1].comparison);
        CHECK(cell.results[1].comparisonReason.find(
                  "the time of the baseline is unknown")
              == 0);
    }
}

TEST_CASE("A time shorter than a step of the clock is no time",
          "[canonique][benchmark][group]")
{
    FakeSystem system;
    system.calibration.resolution = 100.0;

    const auto report
        = Bench("short", system).iterations(2).epochs(3).run(Taking(5));

    const auto &result = report.cells.at(0).results.at(0);
    CHECK(result.timeStatus == BenchTimeStatus::kBelowResolution);
    CHECK(result.epochsBelowResolution == 3);
    CHECK_FALSE(result.nanosecondsPerIteration);
    CHECK(result.samples == std::vector<double>(3, 5.0));
}

TEST_CASE("The costs of the clock and the loop are taken off",
          "[canonique][benchmark][group]")
{
    FakeSystem system;
    system.calibration.measurementOverhead = 20.0;
    system.calibration.iterationOverhead = 2.0;

    const auto report
        = Bench("costs", system).iterations(10).epochs(1).run(Taking(7));

    CHECK(report.calibration.measurementOverhead == 20.0);
    CHECK(report.cells.at(0).results.at(0).nanosecondsPerIteration == 3.0);
}

TEST_CASE("A group refuses what would make its report ambiguous",
          "[canonique][benchmark][group]")
{
    BenchGroup group("names");
    group.baseline("a", [] {
    });

    CHECK_THROWS_WITH(group.candidate("a",
                                      [] {
                                      }),
                      "the group names has two candidates named a");
    CHECK_THROWS_AS(group.baseline("b",
                                   [] {
                                   }),
                    std::invalid_argument);
    CHECK_THROWS_AS(group.types<int>(), std::invalid_argument);
    CHECK_THROWS_WITH(BenchGroup("none").run(),
                      "the benchmark group none has no candidate");
    CHECK_THROWS_AS(BenchGroup("none").types<int>().run(),
                    std::invalid_argument);
}

TEST_CASE("The parameters of a benchmark make its cells",
          "[canonique][benchmark][parameters]")
{
    FakeSystem system;
    Bench bench("parameters", system);
    bench.epochs(1).iterations(1);
    std::vector<std::int64_t> seen;
    const auto body = [&seen](BenchMeter &meter) {
        seen.push_back(meter.arguments().empty() ? -1 : meter.argument());
        meter.measure(Taking(1));
    };
    using Sets = std::vector<std::vector<std::int64_t>>;

    SECTION("none")
    {
        const auto report = bench.run(body);
        CHECK(ArgumentsOf(report) == Sets{ {} });
        CHECK(seen == std::vector<std::int64_t>{ -1 });
    }

    SECTION("range, by 8 unless told otherwise")
    {
        bench.range(1, 100);
        CHECK(ArgumentsOf(bench.run(body))
              == Sets{ { 1 }, { 8 }, { 64 }, { 100 } });
        CHECK(seen == std::vector<std::int64_t>{ 1, 8, 64, 100 });
    }

    SECTION("range from 0 and to one of its powers")
    {
        bench.range(0, 8, 2);
        CHECK(ArgumentsOf(bench.run(body))
              == Sets{ { 0 }, { 1 }, { 2 }, { 4 }, { 8 } });
    }

    SECTION("range of one value, and up to the largest")
    {
        constexpr std::int64_t kLargest = INT64_MAX;
        bench.range(5, 5).range(0, 0).range(kLargest / 2, kLargest, 2);
        CHECK(ArgumentsOf(bench.run(body))
              == Sets{ { 5 },
                       { 0 },
                       { kLargest / 2 },
                       { (kLargest / 2) * 2 },
                       { kLargest } });
    }

    SECTION("dense range, args and cartesian add up in the order of the calls")
    {
        bench.denseRange(-1, 2, 2).args({ 9, 8 }).cartesian(
            { { 1, 2 }, { 3, 4 } });
        CHECK(ArgumentsOf(bench.run(body))
              == Sets{ { -1 },
                       { 1 },
                       { 9, 8 },
                       { 1, 3 },
                       { 1, 4 },
                       { 2, 3 },
                       { 2, 4 } });
    }

    SECTION("a parameter that is not there")
    {
        CHECK_THROWS_AS(bench.run([](BenchMeter &meter) {
            static_cast<void>(meter.argument(1));
        }),
                        std::out_of_range);
    }
}

TEST_CASE("Empty and impossible parameter lists are refused",
          "[canonique][benchmark][parameters]")
{
    Bench bench("refused");

    CHECK_THROWS_AS(bench.args({}), std::invalid_argument);
    CHECK_THROWS_AS(bench.cartesian({}), std::invalid_argument);
    CHECK_THROWS_AS(bench.cartesian({ { 1 }, {} }), std::invalid_argument);
    CHECK_THROWS_AS(bench.range(2, 1), std::invalid_argument);
    CHECK_THROWS_AS(bench.range(-1, 1), std::invalid_argument);
    CHECK_THROWS_AS(bench.range(1, 10, 1), std::invalid_argument);
    CHECK_THROWS_AS(bench.denseRange(2, 1), std::invalid_argument);
    CHECK_THROWS_AS(bench.denseRange(1, 2, 0), std::invalid_argument);
    CHECK_THROWS_AS(bench.denseRange(INT64_MIN, INT64_MAX),
                    std::invalid_argument);
    CHECK_THROWS_AS(bench.denseRange(1, 10001), std::invalid_argument);
    bench.denseRange(1, 10000);
    CHECK_THROWS_AS(bench.args({ 1 }), std::invalid_argument);
}

TEST_CASE("Settings that would measure nothing are refused",
          "[canonique][benchmark][parameters]")
{
    Bench bench("refused");

    CHECK_THROWS_AS(bench.epochs(0), std::invalid_argument);
    CHECK_THROWS_AS(bench.iterations(0), std::invalid_argument);
    CHECK_THROWS_AS(bench.epochTime(nanoseconds(0)), std::invalid_argument);
    CHECK_THROWS_AS(bench.warmup(nanoseconds(-1)), std::invalid_argument);
    CHECK_THROWS_AS(bench.minTime(nanoseconds(-1)), std::invalid_argument);
    CHECK_THROWS_AS(bench.maxTime(nanoseconds(0)), std::invalid_argument);
    CHECK_THROWS_AS(bench.precision(-0.1), std::invalid_argument);
    CHECK_THROWS_AS(bench.confidence(1.0), std::invalid_argument);
    CHECK_THROWS_AS(bench.threshold(-1.0), std::invalid_argument);
    CHECK_THROWS_AS(bench.maximumBatch(0), std::invalid_argument);
    CHECK_THROWS_AS(bench.expectMaxLatency(nanoseconds(-1)),
                    std::invalid_argument);
    CHECK_THROWS_AS(bench.expectMinThroughput(0.0), std::invalid_argument);
}

TEST_CASE("types() measures for every type",
          "[canonique][benchmark][parameters]")
{
    FakeSystem system;
    std::vector<std::size_t> sizes;

    SECTION("a body that is the work")
    {
        const auto report = Bench("types", system)
                                .epochs(1)
                                .iterations(1)
                                .types<char, std::uint64_t>()
                                .run([&sizes](auto type) {
                                    using Value = typename decltype(type)::type;
                                    sizes.push_back(sizeof(Value));
                                });
        REQUIRE(report.cells.size() == 2);
        CHECK(report.cells[0].type == "char");
        CHECK_FALSE(report.cells[1].type.empty());
        CHECK(report.cells[1].type != report.cells[0].type);
        CHECK(sizes == std::vector<std::size_t>{ 1, 8 });
    }

    SECTION("a group whose bodies take the meter, crossed with parameters")
    {
        const auto body = [&sizes](BenchMeter &meter, auto type) {
            using Value = typename decltype(type)::type;
            sizes.push_back(sizeof(Value)
                            * static_cast<std::size_t>(meter.argument()));
            meter.measure(Taking(1));
        };
        const auto report = BenchGroup("types", system)
                                .epochs(1)
                                .iterations(1)
                                .args({ 10 })
                                .args({ 100 })
                                .types<char, std::uint32_t>()
                                .baseline("a", body)
                                .run();
        REQUIRE(report.cells.size() == 4);
        CHECK(report.cells[0].type == "char");
        CHECK(report.cells[1].type == "char");
        CHECK(report.cells[1].arguments == std::vector<std::int64_t>{ 100 });
        CHECK(sizes == std::vector<std::size_t>{ 10, 100, 40, 400 });
    }

    SECTION("settings may follow types()")
    {
        const auto report = Bench("types", system)
                                .types<int>()
                                .epochs(2)
                                .iterations(3)
                                .run([](BenchType<int>) {
                                    ManualClock::Advance(1);
                                });
        CHECK(report.cells.at(0).results.at(0).totalIterations == 6);
    }
}

TEST_CASE("The name of a type is read from what the compiler wrote",
          "[canonique][benchmark][parameters]")
{
    CHECK(BenchTypeName("const char* f() [with Measured = int]") == "int");
    CHECK(BenchTypeName("const char *f() [Measured = std::array<int, 2>]")
          == "std::array<int, 2>");
    CHECK(BenchTypeName("const char* f() [with Measured = int[3]; T = int]")
          == "int[3]");
    CHECK(BenchTypeName("const char *__cdecl N::BenchTypeSignature<class "
                        "A<int>>(void) noexcept")
          == "class A<int>");
    CHECK(BenchTypeName("something else") == "something else");
}

TEST_CASE("A budget is judged and reported where it was set",
          "[canonique][benchmark][budget]")
{
    FakeSystem system;
    Bench bench("budgets", system);
    bench.epochs(2).iterations(4);

    SECTION("latency")
    {
        const int line = __LINE__ + 1;
        bench.expectMaxLatency(nanoseconds(10));
        bench.expectMaxLatency(nanoseconds(9));
        const auto report = bench.run(Taking(10));

        const auto &budgets = report.cells.at(0).results.at(0).budgets;
        REQUIRE(budgets.size() == 2);
        CHECK(budgets[0].status == BenchBudgetStatus::kPassed);
        CHECK(budgets[0].actual == 10.0);
        CHECK(budgets[1].status == BenchBudgetStatus::kFailed);
        CHECK_FALSE(report.Passed());
        REQUIRE(system.reports.size() == 2);
        CHECK(system.reports[0].passed);
        CHECK_FALSE(system.reports[1].passed);
        CHECK(system.reports[0].line == line);
        CHECK(system.reports[1].line == line + 1);
        // Compilers differ in how much of the path they give.
        CHECK(system.reports[0].file.find("BenchmarkBench.tests.cpp")
              != std::string::npos);
        CHECK(system.reports[1].message
              == "benchmark \"budgets\": at most 9 ns per iteration: broken, "
                 "measured 10");
    }

    SECTION("latency of work that has no time is unknown, not kept")
    {
        bench.expectMaxLatency(nanoseconds(1000));
        const auto report = bench.run(Taking(0));

        const auto &judged = report.cells.at(0).results.at(0).budgets.at(0);
        CHECK(judged.status == BenchBudgetStatus::kUnknown);
        CHECK_FALSE(judged.actual);
        CHECK_FALSE(judged.reason.empty());
        CHECK_FALSE(report.Passed());
        CHECK_FALSE(system.reports.at(0).passed);
    }

    SECTION("throughput of iterations, bytes and items")
    {
        bench.bytesPerIteration(64)
            .expectMinThroughput(1e8)
            .expectMinThroughput(6.4e9, BenchUnit::kBytes)
            .expectMinThroughput(6.5e9, BenchUnit::kBytes)
            .expectMinThroughput(1.0, BenchUnit::kItems);
        const auto report = bench.run(Taking(10));

        const auto &result = report.cells.at(0).results.at(0);
        CHECK(result.bytesPerSecond == 6.4e9);
        CHECK_FALSE(result.itemsPerSecond);
        REQUIRE(result.budgets.size() == 4);
        CHECK(result.budgets[0].status == BenchBudgetStatus::kPassed);
        CHECK(result.budgets[1].status == BenchBudgetStatus::kPassed);
        CHECK(result.budgets[2].status == BenchBudgetStatus::kFailed);
        CHECK(result.budgets[3].status == BenchBudgetStatus::kUnknown);
        CHECK(result.budgets[3].reason == "itemsPerIteration() was not given");
    }

    SECTION("allocations without hooks are unknown, not none")
    {
        bench.expectZeroAllocations();
        const auto report = bench.run(Taking(10));

        const auto &result = report.cells.at(0).results.at(0);
        CHECK_FALSE(result.allocations);
        CHECK(result.budgets.at(0).status == BenchBudgetStatus::kUnknown);
        CHECK(result.budgets.at(0).reason
              == "the program has no allocation hooks "
                 "(CATCH3_DEFINE_ALLOCATION_HOOKS)");
        CHECK_FALSE(report.Passed());
    }

    SECTION("allocations that were not asked for are not counted")
    {
        const auto report = bench.run(Taking(10));

        const auto &result = report.cells.at(0).results.at(0);
        CHECK_FALSE(result.allocations);
        CHECK(result.allocationsReason == "allocations were not tracked");
        CHECK(system.reports.empty());
        CHECK(report.Passed());
    }
}

TEST_CASE("A budget holds for every candidate and every cell",
          "[canonique][benchmark][budget]")
{
    FakeSystem system;

    const auto report = BenchGroup("every", system)
                            .epochs(1)
                            .iterations(1)
                            .args({ 1 })
                            .args({ 2 })
                            .expectMaxLatency(nanoseconds(15))
                            .baseline("ten", Taking(10))
                            .candidate("twenty", Taking(20))
                            .run();

    REQUIRE(system.reports.size() == 4);
    CHECK(system.reports[0].passed);
    CHECK_FALSE(system.reports[1].passed);
    CHECK(system.reports[3].message.find(
              "benchmark \"every\", candidate \"twenty\", parameters 2:")
          == 0);
    CHECK_FALSE(report.Passed());
}

TEST_CASE("A budget that is kept is a passing assertion",
          "[canonique][benchmark][budget]")
{
    const auto report
        = Bench("kept")
              .epochs(2)
              .iterations(1000)
              .expectMaxLatency(std::chrono::seconds(10))
              .run([] {
                  // Far longer than the empty loop, so that it
                  // has a time on any machine.
                  for (volatile int step = 0; step < 200; step = step + 1)
                  {
                  }
              });

    CHECK(report.cells.at(0).results.at(0).budgets.size() == 1);
}

TEST_CASE("A budget that cannot be judged fails the test case",
          "[canonique][benchmark][budget][!shouldfail]")
{
    // These tests have no allocation hooks.
    Bench("unknown").epochs(1).iterations(1).expectZeroAllocations().run([] {
    });
}

BENCHMARK_CASE("A benchmark case runs like a test case",
               "[canonique][benchmark][case]")
{
    const auto report = Bench("case").epochs(1).iterations(1).run([] {
    });

    CHECK(report.cells.size() == 1);
}

BENCHMARK_CASE("A benchmark case needs no tags")
{
    CHECK(true);
}

TEST_CASE("A benchmark case is a hidden benchmark",
          "[canonique][benchmark][case]")
{
    const auto &tests
        = Catch::getRegistryHub().getTestCaseRegistry().getAllTests();
    int found = 0;
    for (const auto &test : tests)
    {
        const auto &info = test.getTestCaseInfo();
        if (info.name == "A benchmark case runs like a test case"
            || info.name == "A benchmark case needs no tags")
        {
            ++found;
            CHECK(info.isHidden());
        }
    }
    CHECK(found == 2);
}
