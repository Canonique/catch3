// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark/Stats.hpp>
#include <Progmasoft/Catch3/ForAll.hpp>
#include <Progmasoft/Catch3/Matchers/FloatingPoint.hpp>
#include <Progmasoft/Catch3/Strategy/Numeric.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <vector>

// The expected numbers come from R 4.6 (mean, sd, quantile with type 7, mad
// with constant 1, IQR) and, for the bootstrap, from a separate Python
// implementation of the same generator and the BCa formulas, with
// statistics.NormalDist for the normal quantile. Some are worked out by hand,
// as said beside them.

namespace
{
    using Canonique::Catch3::BenchmarkRandom;
    using Canonique::Catch3::BootstrapInterval;
    using Canonique::Catch3::BootstrapOptions;
    using Canonique::Catch3::BootstrapStatistic;
    using Canonique::Catch3::ClassifyOutliers;
    using Canonique::Catch3::OutlierClass;
    using Canonique::Catch3::Percentile;
    using Canonique::Catch3::SampleSummary;
    using Canonique::Catch3::StatisticStatus;
    using Canonique::Catch3::StatisticStatusName;
    using Canonique::Catch3::SummarizeSamples;
    using Catch::Matchers::WithinAbs;
    using Catch::Matchers::WithinRel;
    using Progmasoft::Catch3::ForAll;
    using Progmasoft::Catch3::PropertyOptions;
    using Progmasoft::Catch3::PropertyStatus;
    using Progmasoft::Catch3::SizeRange;
    namespace Gen = Progmasoft::Catch3::Gen;

    constexpr double kClose = 1e-12;

    [[nodiscard]] std::vector<double>
    Skewed()
    {
        return { 12, 15, 11, 19, 14, 13, 18, 16, 40, 17, 10 };
    }

    constexpr double kNan = std::numeric_limits<double>::quiet_NaN();
    constexpr double kInfinity = std::numeric_limits<double>::infinity();

    [[nodiscard]] PropertyOptions
    Trials()
    {
        PropertyOptions options;
        options.Trials = 200;
        options.Seed = 0xBE7C4;
        return options;
    }

    /// Integers, so that shifts are exact and ties are common.
    [[nodiscard]] std::vector<double>
    ToSamples(const std::vector<int> &values)
    {
        return { values.begin(), values.end() };
    }

    [[nodiscard]] auto
    Samples()
    {
        return Gen::Vectors(Gen::Integers<int>(-50, 50), SizeRange{ 2, 40 });
    }

    [[nodiscard]] std::vector<double>
    Shifted(std::vector<double> values, double by)
    {
        for (double &value : values)
        {
            value += by;
        }
        return values;
    }

    [[nodiscard]] std::vector<double>
    Scaled(std::vector<double> values, double by)
    {
        for (double &value : values)
        {
            value *= by;
        }
        return values;
    }
} // namespace

TEST_CASE("Summaries agree with R on a skewed sample",
          "[canonique][benchmark][stats]")
{
    const SampleSummary summary = SummarizeSamples(Skewed());

    CHECK(summary.status == StatisticStatus::kOk);
    CHECK(summary.count == 11);
    CHECK(summary.minimum == 10.0);
    CHECK(summary.maximum == 40.0);
    CHECK_THAT(summary.mean, WithinRel(16.818181818181817, kClose));
    CHECK_THAT(summary.standardDeviation,
               WithinRel(8.2075353403830285, kClose));
    CHECK(summary.median == 15.0);
    CHECK(summary.lowerQuartile == 12.5);
    CHECK(summary.upperQuartile == 17.5);
    CHECK_THAT(summary.percentile90, WithinRel(19.0, kClose));
    CHECK_THAT(summary.percentile95, WithinRel(29.5, kClose));
    CHECK_THAT(summary.percentile99, WithinRel(37.900000000000006, kClose));
    CHECK_THAT(summary.percentile999, WithinRel(39.790000000000006, kClose));
    CHECK(summary.medianAbsoluteDeviation == 3.0);
    CHECK(summary.interquartileRange == 5.0);
}

TEST_CASE("Percentiles interpolate between order statistics",
          "[canonique][benchmark][stats]")
{
    // By hand: position (n - 1) p / 100 in the sorted 10, 20, 30, 40.
    const std::vector<double> values{ 40, 10, 30, 20 };

    CHECK(Percentile(values, 0.0) == 10.0);
    CHECK(Percentile(values, 50.0) == 25.0);
    CHECK_THAT(Percentile(values, 90.0), WithinRel(37.0, kClose));
    CHECK(Percentile(values, 100.0) == 40.0);
    CHECK(Percentile({ 7.0 }, 99.9) == 7.0);
    CHECK(std::isnan(Percentile({}, 50.0)));
    CHECK(std::isnan(Percentile(values, -1.0)));
    CHECK(std::isnan(Percentile(values, 100.5)));
    CHECK(std::isnan(Percentile(values, kNan)));
    CHECK(std::isnan(Percentile({ 1.0, kNan }, 50.0)));
}

TEST_CASE("Summaries say when there is nothing to summarize",
          "[canonique][benchmark][stats]")
{
    const SampleSummary none = SummarizeSamples({});
    CHECK(none.status == StatisticStatus::kTooFewSamples);
    CHECK(std::isnan(none.mean));

    const SampleSummary one = SummarizeSamples({ 5.0 });
    CHECK(one.status == StatisticStatus::kOk);
    CHECK(one.mean == 5.0);
    CHECK(one.percentile999 == 5.0);
    CHECK(std::isnan(one.standardDeviation));

    // The rounded mean of three times 0.1 is not 0.1; the spread must still
    // be exactly zero.
    const SampleSummary equal = SummarizeSamples({ 0.1, 0.1, 0.1 });
    CHECK(equal.status == StatisticStatus::kOk);
    CHECK(equal.mean == 0.1);
    CHECK(equal.standardDeviation == 0.0);

    for (const double bad : { kNan, kInfinity, -kInfinity })
    {
        const SampleSummary summary = SummarizeSamples({ 1.0, bad });
        CHECK(summary.status == StatisticStatus::kNonFiniteInput);
        CHECK(std::isnan(summary.median));
    }
}

TEST_CASE("Summaries do not overflow on huge samples",
          "[canonique][benchmark][stats]")
{
    const SampleSummary summary
        = SummarizeSamples({ 1e308, 1.5e308, 1e308, 1.5e308 });

    CHECK(summary.status == StatisticStatus::kOk);
    CHECK_THAT(summary.mean, WithinRel(1.25e308, kClose));
    // By hand: four distances of 0.25e308, squared, over three.
    CHECK_THAT(summary.standardDeviation,
               WithinRel(0.25e308 * std::sqrt(4.0 / 3.0), 1e-9));
}

TEST_CASE("The extremes of a summary are samples as they were given",
          "[canonique][benchmark][stats]")
{
    // Divided by the scale of the largest one, the smallest would become 0.
    const double tiny = std::numeric_limits<double>::denorm_min();
    const double huge = std::numeric_limits<double>::max();

    const SampleSummary summary = SummarizeSamples({ huge, tiny, 1.0 });

    CHECK(summary.minimum == tiny);
    CHECK(summary.maximum == huge);
}

TEST_CASE("Summaries follow shifts, scales and permutations",
          "[canonique][benchmark][stats]")
{
    const auto result = ForAll(
        Trials(),
        Samples(),
        Gen::Integers<int>(-1000, 1000),
        [](const std::vector<int> &drawn, int by) {
            const std::vector<double> values = ToSamples(drawn);
            std::vector<double> reversed = values;
            std::reverse(reversed.begin(), reversed.end());
            const SampleSummary base = SummarizeSamples(values);
            const SampleSummary turned = SummarizeSamples(reversed);
            const SampleSummary moved = SummarizeSamples(Shifted(values, by));
            const SampleSummary scaled = SummarizeSamples(Scaled(values, 8.0));

            const auto close = [](double left, double right) {
                return std::fabs(left - right) <= 1e-9;
            };
            return turned.mean == base.mean && turned.median == base.median
                   && turned.standardDeviation == base.standardDeviation
                   && close(moved.mean, base.mean + by)
                   && close(moved.median, base.median + by)
                   && close(moved.percentile99, base.percentile99 + by)
                   && close(moved.standardDeviation, base.standardDeviation)
                   && close(moved.medianAbsoluteDeviation,
                            base.medianAbsoluteDeviation)
                   && close(moved.interquartileRange, base.interquartileRange)
                   && scaled.mean == 8.0 * base.mean
                   && scaled.median == 8.0 * base.median
                   && scaled.standardDeviation == 8.0 * base.standardDeviation
                   && base.minimum <= base.lowerQuartile
                   && base.lowerQuartile <= base.median
                   && base.median <= base.upperQuartile
                   && base.upperQuartile <= base.percentile90
                   && base.percentile90 <= base.percentile999
                   && base.percentile999 <= base.maximum;
        });

    INFO(result.Describe());
    CHECK(result.Status == PropertyStatus::kPassed);
}

TEST_CASE("Outliers are classed by Tukey's fences and modified Z scores",
          "[canonique][benchmark][stats]")
{
    // By hand: median 14, quartiles 11 and 17, so the fences are 2 and 26,
    // -7 and 35; the MAD is 3.
    const std::vector<double> values{ 14, -10, 45, 10, 11, 27, 12,
                                      13, -1,  15, 16, 17, 18 };

    const auto report = ClassifyOutliers(values);

    CHECK(report.status == StatisticStatus::kOk);
    CHECK(report.lowerInnerFence == 2.0);
    CHECK(report.upperInnerFence == 26.0);
    CHECK(report.lowerOuterFence == -7.0);
    CHECK(report.upperOuterFence == 35.0);
    CHECK(report.lowSevere == 1);
    CHECK(report.lowMild == 1);
    CHECK(report.highMild == 1);
    CHECK(report.highSevere == 1);
    REQUIRE(report.tukeyClasses.size() == values.size());
    CHECK(report.tukeyClasses[0] == OutlierClass::kNone);
    CHECK(report.tukeyClasses[1] == OutlierClass::kLowSevere);
    CHECK(report.tukeyClasses[2] == OutlierClass::kHighSevere);
    CHECK(report.tukeyClasses[5] == OutlierClass::kHighMild);
    CHECK(report.tukeyClasses[8] == OutlierClass::kLowMild);
    CHECK(report.modifiedZOutliers == 2);
    REQUIRE(report.modifiedZScores.size() == values.size());
    CHECK_THAT(report.modifiedZScores[1], WithinRel(0.6745 * -8.0, kClose));
}

TEST_CASE("Modified Z falls back to the mean deviation when the MAD is zero",
          "[canonique][benchmark][stats]")
{
    // By hand: median 5, MAD 0, mean absolute deviation 26 / 7.
    const auto report = ClassifyOutliers({ 5, 5, 5, 5, 5, 6, 30 });

    CHECK(report.status == StatisticStatus::kOk);
    CHECK(report.modifiedZOutliers == 1);
    REQUIRE(report.modifiedZScores.size() == 7);
    CHECK_THAT(report.modifiedZScores[6],
               WithinRel(25.0 / (1.253314 * 26.0 / 7.0), kClose));
}

TEST_CASE("Outlier classes have defined degenerate cases",
          "[canonique][benchmark][stats]")
{
    CHECK(ClassifyOutliers({ 1, 2, 3 }).status
          == StatisticStatus::kTooFewSamples);
    CHECK(ClassifyOutliers({}).status == StatisticStatus::kTooFewSamples);
    CHECK(ClassifyOutliers({ 1, 2, 3, kNan }).status
          == StatisticStatus::kNonFiniteInput);

    const auto equal = ClassifyOutliers({ 3, 3, 3, 3, 3 });
    CHECK(equal.status == StatisticStatus::kZeroVariance);
    CHECK(equal.highSevere == 0);
    CHECK(equal.modifiedZOutliers == 0);

    // The interquartile range is zero, so any other value is severe.
    const auto spike = ClassifyOutliers({ 5, 5, 5, 5, 5, 5, 6 });
    CHECK(spike.status == StatisticStatus::kOk);
    CHECK(spike.highSevere == 1);
}

TEST_CASE("The benchmark generator is SplitMix64",
          "[canonique][benchmark][stats]")
{
    // The sequence of the reference implementation for seed 0.
    BenchmarkRandom zero(0);
    CHECK(zero.Next() == 0xE220A8397B1DCDAFULL);
    CHECK(zero.Next() == 0x6E789E6AA1B965F4ULL);
    CHECK(zero.Next() == 0x06C45D188009454FULL);

    BenchmarkRandom other(1234567);
    CHECK(other.Next() == 6457827717110365317ULL);
    CHECK(other.Next() == 3203168211198807973ULL);

    BenchmarkRandom bounded(42);
    for (const std::uint64_t expected : { 3, 1, 8, 4, 0, 2, 5, 8 })
    {
        CHECK(bounded.Below(10) == expected);
    }
    // Half of all numbers are rejected for this bound.
    BenchmarkRandom huge(42);
    CHECK(huge.Below((1ULL << 63U) + 1U) == 4456085495900499604ULL);
    CHECK(huge.Below((1ULL << 63U) + 1U) == 6792609088808213253ULL);
    CHECK(huge.Below(1) == 0);
    CHECK(huge.Below(0) == 0);
}

TEST_CASE("BCa bootstrap intervals match an independent implementation",
          "[canonique][benchmark][stats]")
{
    BootstrapOptions options;
    options.resamples = 2000;
    options.seed = 7;

    const auto mean
        = BootstrapInterval(Skewed(), BootstrapStatistic::kMean, options);
    CHECK(mean.status == StatisticStatus::kOk);
    CHECK_THAT(mean.estimate, WithinRel(16.818181818181817, kClose));
    CHECK_THAT(mean.lower, WithinRel(13.909090909090908, 1e-10));
    CHECK_THAT(mean.upper, WithinRel(24.276022960488927, 1e-10));
    CHECK_THAT(mean.biasCorrection, WithinRel(0.14463381174882106, 1e-10));
    CHECK_THAT(mean.acceleration, WithinRel(0.11209841563187478, 1e-10));

    const auto median
        = BootstrapInterval(Skewed(), BootstrapStatistic::kMedian, options);
    CHECK(median.status == StatisticStatus::kOk);
    CHECK(median.estimate == 15.0);
    CHECK(median.lower == 12.0);
    CHECK(median.upper == 18.0);
    CHECK_THAT(median.biasCorrection, WithinRel(0.012533469508069278, 1e-9));
    CHECK(median.acceleration == 0.0);

    options.resamples = 1000;
    options.seed = 12345;
    options.confidence = 0.90;
    const auto skewed
        = BootstrapInterval({ 1, 2, 2, 3, 3, 3, 4, 4, 5, 9, 15, 40 },
                            BootstrapStatistic::kMean,
                            options);
    CHECK_THAT(skewed.lower, WithinRel(4.083333333333333, 1e-10));
    CHECK_THAT(skewed.upper, WithinRel(16.076877838032164, 1e-10));
    CHECK_THAT(skewed.biasCorrection, WithinRel(0.14210128904470282, 1e-10));
    CHECK_THAT(skewed.acceleration, WithinRel(0.1177061482157285, 1e-10));
}

TEST_CASE("Bootstrap intervals depend on the seed and not on the order",
          "[canonique][benchmark][stats]")
{
    BootstrapOptions options;
    options.resamples = 500;
    std::vector<double> reversed = Skewed();
    std::reverse(reversed.begin(), reversed.end());

    const auto first
        = BootstrapInterval(Skewed(), BootstrapStatistic::kMean, options);
    const auto again
        = BootstrapInterval(reversed, BootstrapStatistic::kMean, options);
    options.seed += 1;
    const auto other
        = BootstrapInterval(Skewed(), BootstrapStatistic::kMean, options);

    CHECK(first.lower == again.lower);
    CHECK(first.upper == again.upper);
    CHECK((first.lower != other.lower || first.upper != other.upper));
    CHECK(first.lower < first.estimate);
    CHECK(first.estimate < first.upper);
}

TEST_CASE("Bootstrap intervals have defined degenerate cases",
          "[canonique][benchmark][stats]")
{
    const auto statistic = BootstrapStatistic::kMean;

    CHECK(BootstrapInterval({}, statistic).status
          == StatisticStatus::kTooFewSamples);
    const auto one = BootstrapInterval({ 4.0 }, statistic);
    CHECK(one.status == StatisticStatus::kTooFewSamples);
    CHECK(one.estimate == 4.0);
    CHECK(std::isnan(one.lower));

    const auto equal = BootstrapInterval({ 0.1, 0.1, 0.1 }, statistic);
    CHECK(equal.status == StatisticStatus::kZeroVariance);
    CHECK(equal.estimate == 0.1);
    CHECK(equal.lower == 0.1);
    CHECK(equal.upper == 0.1);

    CHECK(BootstrapInterval({ 1.0, kNan }, statistic).status
          == StatisticStatus::kNonFiniteInput);

    BootstrapOptions options;
    for (const double confidence : { 0.0, 1.0, -0.5, kNan })
    {
        options.confidence = confidence;
        CHECK(BootstrapInterval(Skewed(), statistic, options).status
              == StatisticStatus::kInvalidArgument);
    }
    options.confidence = 0.95;
    options.resamples = 99;
    CHECK(BootstrapInterval(Skewed(), statistic, options).status
          == StatisticStatus::kInvalidArgument);
}

TEST_CASE("Statistic statuses have names", "[canonique][benchmark][stats]")
{
    CHECK(StatisticStatusName(StatisticStatus::kOk) == "ok");
    CHECK(StatisticStatusName(StatisticStatus::kTooFewSamples)
          == "too few samples");
    CHECK(StatisticStatusName(StatisticStatus::kNonFiniteInput)
          == "non-finite input");
    CHECK(StatisticStatusName(StatisticStatus::kZeroVariance)
          == "zero variance");
    CHECK(StatisticStatusName(StatisticStatus::kInvalidArgument)
          == "invalid argument");
}
