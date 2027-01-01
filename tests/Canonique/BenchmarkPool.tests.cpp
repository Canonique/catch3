// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// Samples of several processes: the intervals that count the difference
// between processes, and one report from those of each of them.

#include <Canonique/BenchmarkEngine.hpp>
#include <Canonique/BenchmarkResampling.hpp>
#include <Canonique/Catch3/Benchmark.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <chrono>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "BenchmarkFakes.hpp"

namespace
{
    namespace Bench = Canonique::Catch3;
    namespace Detail = Canonique::Catch3::Detail;
    using BenchmarkFakes::FakeSystem;
    using BenchmarkFakes::Taking;
    using Progmasoft::Catch3::Runner::JsonValue;

    /// Twelve samples around `center`, a few apart.
    std::vector<double>
    Around(double center)
    {
        std::vector<double> samples;
        samples.reserve(12);
        for (int index = 0; index < 12; ++index)
        {
            samples.push_back(center + static_cast<double>(index % 4));
        }
        return samples;
    }

    Bench::ComparisonOptions
    Options()
    {
        Bench::ComparisonOptions options;
        options.bootstrap.resamples = 2000;
        return options;
    }

    /// The entries of one process: a benchmark "work" that takes `ns`.
    std::vector<JsonValue>
    Process(std::int64_t ns, double latencyLimit = 1000.0)
    {
        FakeSystem system;
        system.counters.Count(Bench::Counter::kCycles, 40);
        system.counters.Count(Bench::Counter::kInstructions, 80);
        const auto report
            = Bench::Bench("work", system)
                  .epochs(10)
                  .iterations(4)
                  .counters(true)
                  .bytesPerIteration(8)
                  .expectMaxLatency(
                      std::chrono::duration<double, std::nano>(latencyLimit))
                  .run(Taking(ns));
        return { Detail::BenchEntryJson(report) };
    }

    const JsonValue &
    FirstResult(const JsonValue &entry)
    {
        return entry["cells"].Items().front()["results"].Items().front();
    }
} // namespace

TEST_CASE("One process a side is compared as its samples are",
          "[canonique][benchmark][processes]")
{
    const Detail::SampleGroups before{ Around(100.0) };
    const Detail::SampleGroups after{ Around(130.0) };
    const auto grouped
        = Detail::CompareGroupedSamples(before, after, Options());
    const auto plain
        = Bench::CompareSamples(before.front(), after.front(), Options());
    CHECK(grouped.verdict == plain.verdict);
    CHECK(grouped.verdict == Bench::ComparisonVerdict::kSlower);
    CHECK(grouped.shift.relativeLower == plain.shift.relativeLower);
    CHECK(grouped.shift.relativeUpper == plain.shift.relativeUpper);
}

TEST_CASE("Processes that disagree keep a difference undecided",
          "[canonique][benchmark][processes]")
{
    // One of the three processes of the candidate is slow by chance, as a bad
    // address layout makes it. Its samples are a third of all.
    const Detail::SampleGroups before{ Around(100.0),
                                       Around(100.0),
                                       Around(100.0) };
    const Detail::SampleGroups after{ Around(200.0),
                                      Around(200.0),
                                      Around(100.0) };

    // Pooled samples alone call it slower: they count 36 independent samples.
    const auto pooled = Bench::CompareSamples(Detail::Flatten(before),
                                              Detail::Flatten(after),
                                              Options());
    REQUIRE(pooled.verdict == Bench::ComparisonVerdict::kSlower);

    const auto grouped
        = Detail::CompareGroupedSamples(before, after, Options());
    CHECK(grouped.status == Bench::StatisticStatus::kOk);
    CHECK(grouped.verdict == Bench::ComparisonVerdict::kUndecided);
    CHECK(grouped.shift.relativeLower <= 0.03);
    CHECK(grouped.shift.relativeUpper > 0.9);
    CHECK(grouped.shift.shift == pooled.shift.shift);
}

TEST_CASE("Processes that agree on a difference give a verdict",
          "[canonique][benchmark][processes]")
{
    const Detail::SampleGroups before{ Around(100.0),
                                       Around(101.0),
                                       Around(102.0) };
    const Detail::SampleGroups after{ Around(150.0),
                                      Around(151.0),
                                      Around(152.0) };
    CHECK(Detail::CompareGroupedSamples(before, after, Options()).verdict
          == Bench::ComparisonVerdict::kSlower);
    CHECK(Detail::CompareGroupedSamples(after, before, Options()).verdict
          == Bench::ComparisonVerdict::kFaster);
    CHECK(Detail::CompareGroupedSamples(before, before, Options()).verdict
          == Bench::ComparisonVerdict::kEquivalent);
}

TEST_CASE("Grouped samples that say too little give no verdict",
          "[canonique][benchmark][processes]")
{
    // Three samples a side are below the eight a verdict needs.
    const Detail::SampleGroups few{ { 1.0, 2.0 }, { 3.0 } };
    const auto comparison = Detail::CompareGroupedSamples(few, few, Options());
    CHECK(comparison.status == Bench::StatisticStatus::kTooFewSamples);
    CHECK(comparison.verdict == Bench::ComparisonVerdict::kUndecided);

    const Detail::SampleGroups none;
    CHECK(Detail::CompareGroupedSamples(none, few, Options()).verdict
          == Bench::ComparisonVerdict::kUndecided);
    const Detail::SampleGroups broken{
        { 1.0 },
        { std::numeric_limits<double>::infinity() }
    };
    CHECK(Detail::CompareGroupedSamples(broken, few, Options()).status
          == Bench::StatisticStatus::kNonFiniteInput);

    // Equal samples in every process: the shift has no width.
    const Detail::SampleGroups equal{ std::vector<double>(8, 5.0),
                                      std::vector<double>(8, 5.0) };
    const auto same = Detail::CompareGroupedSamples(equal, equal, Options());
    CHECK(same.shift.status == Bench::StatisticStatus::kZeroVariance);
    CHECK(same.verdict == Bench::ComparisonVerdict::kEquivalent);

    Bench::ComparisonOptions wrong = Options();
    wrong.smallestEffect = -1.0;
    const Detail::SampleGroups two{ Around(1.0), Around(2.0) };
    CHECK(Detail::CompareGroupedSamples(two, two, wrong).status
          == Bench::StatisticStatus::kInvalidArgument);
}

TEST_CASE("The interval of a median counts how the processes differ",
          "[canonique][benchmark][processes]")
{
    Bench::BootstrapOptions options;
    options.resamples = 2000;
    // One process of five is slow: a fifth of the samples, which cannot move
    // the median of them all, but in some resamples most processes are it.
    const Detail::SampleGroups groups{ Around(100.0),
                                       Around(100.0),
                                       Around(100.0),
                                       Around(100.0),
                                       Around(200.0) };
    const auto grouped = Detail::GroupedMedianInterval(groups, options);
    const auto pooled
        = Bench::BootstrapInterval(Detail::Flatten(groups),
                                   Bench::BootstrapStatistic::kMedian,
                                   options);
    CHECK(grouped.status == Bench::StatisticStatus::kOk);
    CHECK(grouped.estimate == pooled.estimate);
    CHECK(grouped.upper - grouped.lower > 90.0);
    CHECK(pooled.upper - pooled.lower < 10.0);

    // One process is the interval the engine gives its samples.
    const Detail::SampleGroups one{ Around(100.0) };
    const auto single = Detail::GroupedMedianInterval(one, options);
    const auto plain
        = Bench::BootstrapInterval(one.front(),
                                   Bench::BootstrapStatistic::kMedian,
                                   options);
    CHECK(single.lower == plain.lower);
    CHECK(single.upper == plain.upper);

    const Detail::SampleGroups equal{ { 5.0, 5.0 }, { 5.0 } };
    CHECK(Detail::GroupedMedianInterval(equal, options).status
          == Bench::StatisticStatus::kZeroVariance);
    const Detail::SampleGroups broken{
        { 1.0 },
        { std::numeric_limits<double>::quiet_NaN() }
    };
    CHECK(Detail::GroupedMedianInterval(broken, options).status
          == Bench::StatisticStatus::kNonFiniteInput);
    options.resamples = 1;
    CHECK(Detail::GroupedMedianInterval(groups, options).status
          == Bench::StatisticStatus::kInvalidArgument);
}

TEST_CASE("A report keeps the samples a later comparison needs",
          "[canonique][benchmark][processes]")
{
    const auto entries = Process(100);
    const JsonValue &result = FirstResult(entries.front());
    CHECK(result["samples"].AsUnsigned() == 10U);
    REQUIRE(result["sampleNanoseconds"].Items().size() == 10U);
    CHECK(result["sampleNanoseconds"].Items().front().AsNumber() == 100.0);
}

TEST_CASE("The reports of several processes become one",
          "[canonique][benchmark][processes]")
{
    const auto pooled = Detail::PoolBenchEntries(
        { Process(100), Process(200), Process(300) });
    REQUIRE(pooled.size() == 1U);
    CHECK(pooled.front()["name"].AsString() == "work");
    CHECK(pooled.front()["processes"].AsUnsigned() == 3U);
    const JsonValue &cell = pooled.front()["cells"].Items().front();
    CHECK(cell["epochs"].AsUnsigned() == 30U);

    const JsonValue &result = FirstResult(pooled.front());
    CHECK(result["processes"].AsUnsigned() == 3U);
    CHECK(result["samples"].AsUnsigned() == 30U);
    CHECK(result["totalIterations"].AsUnsigned() == 120U);
    CHECK(result["sampleNanoseconds"].Items().size() == 30U);
    REQUIRE(result["processSamples"].Items().size() == 3U);
    CHECK(result["processSamples"].Items()[2].AsUnsigned() == 10U);
    REQUIRE(result["processMedians"].Items().size() == 3U);
    CHECK(result["processMedians"].Items()[0].AsNumber() == 100.0);
    CHECK(result["processMedians"].Items()[2].AsNumber() == 300.0);

    // The statistics are of all samples, and the interval spans the
    // processes rather than the narrow samples of the pooled set.
    CHECK(result["nanosecondsPerIteration"].AsNumber() == 200.0);
    CHECK(result["summary"]["minimum"].AsNumber() == 100.0);
    CHECK(result["summary"]["maximum"].AsNumber() == 300.0);
    CHECK(result["interval"]["lower"].AsNumber() == 100.0);
    CHECK(result["interval"]["upper"].AsNumber() == 300.0);
    CHECK(result["iterationsPerSecond"].AsNumber() == 5e6);
    CHECK(result["bytesPerSecond"].AsNumber() == 4e7);
    CHECK_FALSE(result["diagnosis"]["drifting"].AsBoolean());

    for (const JsonValue &counter : result["counters"].Items())
    {
        if (counter["name"].AsString() == "cycles")
        {
            CHECK(counter["perIteration"].AsNumber() == 10.0);
            CHECK(counter["countedLoops"].AsUnsigned() == 30U);
        }
    }
    CHECK(result["instructionsPerCycle"].AsNumber() == 2.0);
}

TEST_CASE("A budget one process broke stays broken",
          "[canonique][benchmark][processes]")
{
    const auto pooled = Detail::PoolBenchEntries(
        { Process(100, 150.0), Process(200, 150.0) });
    const auto &budgets = FirstResult(pooled.front())["budgets"].Items();
    REQUIRE(budgets.size() == 1U);
    CHECK(budgets.front()["status"].AsString() == "failed");
    CHECK(budgets.front()["actual"].AsNumber() == 200.0);
}

TEST_CASE("A time one process could not have is counted over all",
          "[canonique][benchmark][processes]")
{
    // Two processes of three measured nothing: most samples say nothing.
    const auto pooled
        = Detail::PoolBenchEntries({ Process(0), Process(0), Process(100) });
    const JsonValue &result = FirstResult(pooled.front());
    CHECK(result["timeStatus"].AsString() == "within-overhead");
    CHECK(result["nanosecondsPerIteration"].IsNull());
    CHECK(result["summary"].IsNull());
    CHECK_FALSE(result["timeReason"].AsString().empty());
    CHECK_FALSE(result["throughputReason"].AsString().empty());
    CHECK(result["iterationsPerSecond"].IsNull());
}

TEST_CASE("Candidates of a group are compared again over every process",
          "[canonique][benchmark][processes]")
{
    const auto process = [](std::int64_t slow, bool extra) {
        FakeSystem system;
        Bench::BenchGroup group("sort", system);
        group.epochs(12).iterations(2).baseline("old", Taking(100));
        group.candidate("new", Taking(slow));
        if (extra)
        {
            group.candidate("only here", Taking(10));
        }
        const auto report = group.run();
        return std::vector<JsonValue>{ Detail::BenchEntryJson(report) };
    };
    const auto pooled = Detail::PoolBenchEntries(
        { process(200, false), process(210, true), process(220, false) });
    REQUIRE(pooled.size() == 1U);
    const auto &results
        = pooled.front()["cells"].Items().front()["results"].Items();
    REQUIRE(results.size() == 3U);
    CHECK(results[0]["comparisonReason"].AsString() == "it is the baseline");
    CHECK(results[1]["comparison"]["verdict"].AsString() == "slower");
    CHECK(results[1]["comparison"]["relativeChange"].AsNumber() > 0.9);
    // A result that one process alone had is pooled over that one.
    CHECK(results[2]["processes"].AsUnsigned() == 1U);
    CHECK(results[2]["comparison"]["verdict"].AsString() == "faster");
}

TEST_CASE("Scaling comes from the pooled throughputs",
          "[canonique][benchmark][processes]")
{
    const auto process = [](std::int64_t ns) {
        FakeSystem system;
        const auto report = Bench::Bench("spread", system)
                                .epochs(4)
                                .iterations(2)
                                .threads({ 1, 2 })
                                .run(Taking(ns));
        return std::vector<JsonValue>{ Detail::BenchEntryJson(report) };
    };
    const auto pooled
        = Detail::PoolBenchEntries({ process(100), process(100) });
    const auto &cells = pooled.front()["cells"].Items();
    REQUIRE(cells.size() == 2U);
    const JsonValue &two = cells[1]["results"].Items().front();
    const JsonValue &one = cells[0]["results"].Items().front();
    CHECK(two["scalingEfficiency"].AsNumber()
          == two["iterationsPerSecond"].AsNumber()
                 / (2.0 * one["iterationsPerSecond"].AsNumber()));
    CHECK(two["threadSummaries"].Items().size() == 2U);
}

TEST_CASE("Two benchmarks of one name in a process stay two",
          "[canonique][benchmark][processes]")
{
    auto first = Process(100);
    auto second = Process(300);
    first.push_back(second.front());
    const auto pooled = Detail::PoolBenchEntries({ first, first });
    REQUIRE(pooled.size() == 2U);
    CHECK(FirstResult(pooled[0])["nanosecondsPerIteration"].AsNumber()
          == 100.0);
    CHECK(FirstResult(pooled[1])["nanosecondsPerIteration"].AsNumber()
          == 300.0);
}

TEST_CASE("The seed of an entry is read from its digits",
          "[canonique][benchmark][processes]")
{
    CHECK(Detail::ParseBenchSeed("12345") == 12345U);
    CHECK(Detail::ParseBenchSeed("18446744073709551615") == UINT64_MAX);
    CHECK(Detail::ParseBenchSeed("") == 0U);
    CHECK(Detail::ParseBenchSeed("7x9") == 7U);
}

TEST_CASE("A report says where it was measured",
          "[canonique][benchmark][processes]")
{
    const JsonValue platform = Detail::BenchPlatformJson();
    CHECK_FALSE(platform["system"].AsString().empty());
    CHECK_FALSE(platform["architecture"].AsString().empty());
    CHECK_FALSE(platform["compiler"].AsString().empty());
    CHECK_FALSE(platform["build"].AsString().empty());
    CHECK(platform["threads"].IsNumber());
}
