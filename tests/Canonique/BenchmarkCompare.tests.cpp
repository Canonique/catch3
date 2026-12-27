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
#include <utility>
#include <vector>

// The expected numbers come from R 4.6: wilcox.test (exact, and with
// correct = TRUE for the normal approximation), t.test, and the median and the
// mean sign of outer(candidate, baseline, "-"). The bootstrap interval of the
// shift comes from a separate Python implementation of the same generator.

namespace
{
    using Canonique::Catch3::BootstrapOptions;
    using Canonique::Catch3::ClassifyEffectSize;
    using Canonique::Catch3::CliffsDelta;
    using Canonique::Catch3::CompareSamples;
    using Canonique::Catch3::ComparisonOptions;
    using Canonique::Catch3::ComparisonVerdict;
    using Canonique::Catch3::ComparisonVerdictName;
    using Canonique::Catch3::EffectSize;
    using Canonique::Catch3::EffectSizeName;
    using Canonique::Catch3::HodgesLehmannShift;
    using Canonique::Catch3::MannWhitneyTest;
    using Canonique::Catch3::StatisticStatus;
    using Canonique::Catch3::WelchTest;
    using Catch::Matchers::WithinRel;
    using Progmasoft::Catch3::ForAll;
    using Progmasoft::Catch3::PropertyOptions;
    using Progmasoft::Catch3::PropertyStatus;
    using Progmasoft::Catch3::SizeRange;
    namespace Gen = Progmasoft::Catch3::Gen;

    constexpr double kClose = 1e-10;
    constexpr double kNan = std::numeric_limits<double>::quiet_NaN();

    [[nodiscard]] std::vector<double>
    BaselineTimes()
    {
        return { 10.2, 9.8, 10.5, 10.1, 9.9, 10.0, 10.3, 10.7, 9.7, 10.4 };
    }
    [[nodiscard]] std::vector<double>
    SlowerTimes()
    {
        return { 11.0, 11.4, 10.9, 10.25, 10.6, 11.5,
                 11.1, 9.95, 10.8, 11.6,  11.7, 10.55 };
    }

    [[nodiscard]] PropertyOptions
    Trials()
    {
        PropertyOptions options;
        options.Trials = 100;
        options.Seed = 0xC0FFEE;
        return options;
    }

    /// Few different values, so that ties are common.
    [[nodiscard]] auto
    Sides()
    {
        return Gen::Vectors(Gen::Integers<int>(-20, 20), SizeRange{ 1, 30 });
    }

    [[nodiscard]] std::vector<double>
    ToSamples(const std::vector<int> &values)
    {
        return { values.begin(), values.end() };
    }

    /// The median of all differences, held and sorted, as the definition says.
    [[nodiscard]] double
    NaiveShift(const std::vector<double> &baseline,
               const std::vector<double> &candidate)
    {
        std::vector<double> differences;
        for (const double x : baseline)
        {
            for (const double y : candidate)
            {
                differences.push_back(y - x);
            }
        }
        std::sort(differences.begin(), differences.end());
        const std::size_t size = differences.size();
        return 0.5 * (differences[(size - 1) / 2] + differences[size / 2]);
    }

    /// Candidate-larger pairs minus candidate-smaller ones, over all pairs.
    [[nodiscard]] double
    NaiveDelta(const std::vector<double> &baseline,
               const std::vector<double> &candidate)
    {
        double sum = 0.0;
        for (const double x : baseline)
        {
            for (const double y : candidate)
            {
                sum += (y > x ? 1.0 : 0.0) - (y < x ? 1.0 : 0.0);
            }
        }
        return sum / static_cast<double>(baseline.size() * candidate.size());
    }

    /// The two-sided exact p-value by listing every way to label the pooled,
    /// untied samples.
    [[nodiscard]] double
    EnumeratedPValue(std::size_t first, std::size_t second, double u)
    {
        const std::size_t total = first + second;
        const double expected = 0.5 * static_cast<double>(first * second);
        const double lower = std::min(u, 2.0 * expected - u);
        std::size_t arrangements = 0;
        std::size_t extreme = 0;
        for (std::uint32_t mask = 0; mask < (1U << total); ++mask)
        {
            std::size_t chosen = 0;
            std::size_t pairs = 0;
            std::size_t others = 0;
            for (std::size_t rank = 0; rank < total; ++rank)
            {
                if ((mask >> rank & 1U) != 0U)
                {
                    ++chosen;
                    pairs += others;
                }
                else
                {
                    ++others;
                }
            }
            if (chosen == second)
            {
                ++arrangements;
                extreme += static_cast<double>(pairs) <= lower ? 1U : 0U;
            }
        }
        return std::min(1.0,
                        2.0 * static_cast<double>(extreme)
                            / static_cast<double>(arrangements));
    }

    /// `count` values spread evenly over [centre - 1, centre + 1].
    [[nodiscard]] std::vector<double>
    Around(double centre, std::size_t count)
    {
        std::vector<double> values;
        for (std::size_t index = 0; index < count; ++index)
        {
            // 37 and count have no common factor, so every step is used once.
            const auto step = static_cast<double>(index * 37 % count);
            values.push_back(centre - 1.0
                             + 2.0 * step / static_cast<double>(count - 1));
        }
        return values;
    }

    [[nodiscard]] ComparisonOptions
    FewResamples()
    {
        ComparisonOptions options;
        options.bootstrap.resamples = 1000;
        return options;
    }
} // namespace

TEST_CASE("Mann-Whitney U agrees with R", "[canonique][benchmark][compare]")
{
    const auto result = MannWhitneyTest(BaselineTimes(), SlowerTimes());

    CHECK(result.status == StatisticStatus::kOk);
    CHECK(result.exact);
    CHECK(result.u == 107.0);
    CHECK_THAT(result.pValue, WithinRel(0.0011289020576946275, kClose));

    const auto tied = MannWhitneyTest({ 1, 2, 2, 3, 4, 4, 4, 5, 6, 7 },
                                      { 2, 4, 4, 5, 5, 6, 7, 7, 8, 9, 9 });
    CHECK_FALSE(tied.exact);
    CHECK(tied.u == 85.5);
    CHECK(tied.z > 0.0);
    CHECK_THAT(tied.pValue, WithinRel(0.032659044558918104, kClose));

    const auto apart = MannWhitneyTest({ 1, 2, 3 }, { 4, 5, 6 });
    CHECK(apart.u == 9.0);
    CHECK_THAT(apart.pValue, WithinRel(0.1, kClose));

    const auto mixed = MannWhitneyTest({ 1, 4, 6, 9 }, { 2, 3, 5, 7, 8 });
    CHECK(mixed.u == 10.0);
    CHECK_THAT(mixed.pValue, WithinRel(1.0, kClose));

    const auto lone = MannWhitneyTest({ 5 }, { 1, 2, 3, 4 });
    CHECK(lone.u == 0.0);
    CHECK_THAT(lone.pValue, WithinRel(0.4, kClose));
}

TEST_CASE("Mann-Whitney is exact up to 50 samples a side",
          "[canonique][benchmark][compare]")
{
    std::vector<double> evens;
    std::vector<double> odds;
    for (int index = 1; index <= 50; ++index)
    {
        evens.push_back(2.0 * index);
        odds.push_back(2.0 * index + 11.0);
    }

    const auto exact = MannWhitneyTest(evens, odds);
    CHECK(exact.exact);
    CHECK(exact.u == 1510.0);
    CHECK_THAT(exact.pValue, WithinRel(0.073535210625697706, kClose));

    odds.push_back(111.0);
    const auto approximate = MannWhitneyTest(evens, odds);
    CHECK_FALSE(approximate.exact);
    CHECK(approximate.u == 1560.0);
    CHECK_THAT(approximate.pValue, WithinRel(0.053306338262246289, kClose));
}

TEST_CASE("Exact Mann-Whitney p-values match an enumeration",
          "[canonique][benchmark][compare]")
{
    BootstrapOptions seeds;
    Canonique::Catch3::BenchmarkRandom random(seeds.seed);
    for (std::size_t first = 1; first <= 7; ++first)
    {
        for (std::size_t second = 1; second <= 7; ++second)
        {
            // Distinct values in a random arrangement.
            std::vector<double> pooled;
            pooled.reserve(first + second);
            for (std::size_t index = 0; index < first + second; ++index)
            {
                pooled.push_back(static_cast<double>(index));
            }
            for (std::size_t index = pooled.size(); index > 1; --index)
            {
                std::swap(
                    pooled[index - 1],
                    pooled[static_cast<std::size_t>(random.Below(index))]);
            }
            const auto middle
                = pooled.begin() + static_cast<std::ptrdiff_t>(first);
            const auto result = MannWhitneyTest({ pooled.begin(), middle },
                                                { middle, pooled.end() });

            INFO("sizes " << first << " and " << second
                          << ", U = " << result.u);
            CHECK(result.exact);
            CHECK_THAT(
                result.pValue,
                WithinRel(EnumeratedPValue(first, second, result.u), kClose));
        }
    }
}

TEST_CASE("Mann-Whitney has defined degenerate cases",
          "[canonique][benchmark][compare]")
{
    CHECK(MannWhitneyTest({}, { 1 }).status == StatisticStatus::kTooFewSamples);
    CHECK(MannWhitneyTest({ 1 }, {}).status == StatisticStatus::kTooFewSamples);
    CHECK(MannWhitneyTest({ 1 }, { kNan }).status
          == StatisticStatus::kNonFiniteInput);

    const auto equal = MannWhitneyTest({ 2, 2, 2 }, { 2, 2 });
    CHECK(equal.status == StatisticStatus::kZeroVariance);
    CHECK(equal.u == 3.0);
    CHECK(equal.pValue == 1.0);

    // Neither side varies, but they differ: the test still applies.
    const auto apart = MannWhitneyTest({ 2, 2, 2, 2, 2 }, { 3, 3, 3, 3, 3 });
    CHECK(apart.status == StatisticStatus::kOk);
    CHECK_FALSE(apart.exact);
    CHECK(apart.u == 25.0);
    CHECK(apart.pValue < 0.01);
}

TEST_CASE("Welch's t-test agrees with R", "[canonique][benchmark][compare]")
{
    const auto result = WelchTest(BaselineTimes(), SlowerTimes());
    CHECK(result.status == StatisticStatus::kOk);
    CHECK_THAT(result.t, WithinRel(4.1790314227146528, kClose));
    CHECK_THAT(result.degreesOfFreedom, WithinRel(18.132628838143749, kClose));
    CHECK_THAT(result.pValue, WithinRel(0.00055605456546288718, kClose));

    const auto pair = WelchTest({ 0, 1 }, { 10, 11 });
    CHECK_THAT(pair.t, WithinRel(14.142135623730949, kClose));
    CHECK_THAT(pair.degreesOfFreedom, WithinRel(2.0, kClose));
    CHECK_THAT(pair.pValue, WithinRel(0.0049628097900108626, kClose));

    const auto oneSided = WelchTest({ 1, 1, 1, 1 }, { 2, 3, 4, 7, 9 });
    CHECK(oneSided.status == StatisticStatus::kOk);
    CHECK_THAT(oneSided.t, WithinRel(3.0678599553894816, kClose));
    CHECK_THAT(oneSided.degreesOfFreedom, WithinRel(4.0, kClose));
    CHECK_THAT(oneSided.pValue, WithinRel(0.037370842347155937, kClose));

    std::vector<double> first;
    std::vector<double> second;
    for (int index = 0; index < 100000; ++index)
    {
        const double value = index % 2 == 0 ? -1.0 : 1.0;
        first.push_back(value);
        second.push_back(value + 0.01);
    }
    const auto large = WelchTest(first, second);
    CHECK_THAT(large.t, WithinRel(2.2360567971319534, 1e-9));
    CHECK_THAT(large.degreesOfFreedom, WithinRel(199997.99999999997, 1e-9));
    CHECK_THAT(large.pValue, WithinRel(0.025349149341630184, 1e-8));
}

TEST_CASE("Welch's t-test has defined degenerate cases",
          "[canonique][benchmark][compare]")
{
    CHECK(WelchTest({ 1 }, { 1, 2 }).status == StatisticStatus::kTooFewSamples);
    CHECK(WelchTest({ 1, 2 }, {}).status == StatisticStatus::kTooFewSamples);
    CHECK(WelchTest({ 1, kNan }, { 1, 2 }).status
          == StatisticStatus::kNonFiniteInput);

    const auto flat = WelchTest({ 1, 1 }, { 2, 2 });
    CHECK(flat.status == StatisticStatus::kZeroVariance);
    CHECK(std::isnan(flat.t));
    CHECK(std::isnan(flat.pValue));

    const auto same = WelchTest({ 1, 2, 3 }, { 1, 2, 3 });
    CHECK(same.t == 0.0);
    CHECK(same.pValue == 1.0);

    const auto huge
        = WelchTest({ 1e300, 2e300, 3e300 }, { 2e300, 3e300, 4e300 });
    CHECK(huge.status == StatisticStatus::kOk);
    CHECK_THAT(huge.t, WithinRel(std::sqrt(1.5), kClose));
}

TEST_CASE("The Hodges-Lehmann shift and its interval agree with references",
          "[canonique][benchmark][compare]")
{
    BootstrapOptions options;
    options.resamples = 1000;
    options.seed = 99;

    const auto estimate
        = HodgesLehmannShift(BaselineTimes(), SlowerTimes(), options);

    CHECK(estimate.status == StatisticStatus::kOk);
    CHECK_THAT(estimate.shift, WithinRel(0.80000000000000071, kClose));
    CHECK_THAT(estimate.lower, WithinRel(0.40000000000000036, kClose));
    CHECK_THAT(estimate.upper, WithinRel(1.1999999999999993, kClose));
    CHECK_THAT(estimate.relativeShift, WithinRel(0.07881773399014787, kClose));
    CHECK_THAT(estimate.relativeLower, WithinRel(0.03883026124478218, kClose));
    CHECK_THAT(estimate.relativeUpper, WithinRel(0.11999999999999993, kClose));
}

TEST_CASE("The Hodges-Lehmann shift has defined degenerate cases",
          "[canonique][benchmark][compare]")
{
    CHECK(HodgesLehmannShift({}, { 1 }).status
          == StatisticStatus::kTooFewSamples);
    CHECK(HodgesLehmannShift({ 1 }, { kNan }).status
          == StatisticStatus::kNonFiniteInput);

    const auto single = HodgesLehmannShift({ 4 }, { 1, 5, 9 });
    CHECK(single.status == StatisticStatus::kTooFewSamples);
    CHECK(single.shift == 1.0);
    CHECK(std::isnan(single.lower));

    const auto flat = HodgesLehmannShift({ 4, 4, 4 }, { 5, 5 });
    CHECK(flat.status == StatisticStatus::kZeroVariance);
    CHECK(flat.shift == 1.0);
    CHECK(flat.lower == 1.0);
    CHECK(flat.upper == 1.0);
    CHECK(flat.relativeUpper == 0.25);

    // No relative shift from a baseline that is not positive.
    const auto zero = HodgesLehmannShift({ 0, 0, 1 }, { 1, 2, 3 });
    CHECK(zero.status == StatisticStatus::kOk);
    CHECK(std::isnan(zero.relativeShift));
    CHECK(std::isnan(zero.relativeLower));

    BootstrapOptions options;
    options.resamples = 10;
    CHECK(HodgesLehmannShift({ 1, 2 }, { 3, 4 }, options).status
          == StatisticStatus::kInvalidArgument);

    const auto huge = HodgesLehmannShift({ -1e308, -1e308 }, { 1e308, 1e308 });
    CHECK(huge.shift == std::numeric_limits<double>::infinity());
}

TEST_CASE("Cliff's delta and its named sizes",
          "[canonique][benchmark][compare]")
{
    const auto result = CliffsDelta(BaselineTimes(), SlowerTimes());
    CHECK(result.status == StatisticStatus::kOk);
    CHECK_THAT(result.delta, WithinRel(0.78333333333333333, kClose));
    CHECK(result.size == EffectSize::kLarge);

    CHECK(ClassifyEffectSize(0.0) == EffectSize::kNegligible);
    CHECK(ClassifyEffectSize(0.146) == EffectSize::kNegligible);
    CHECK(ClassifyEffectSize(-0.147) == EffectSize::kSmall);
    CHECK(ClassifyEffectSize(0.33) == EffectSize::kMedium);
    CHECK(ClassifyEffectSize(-0.474) == EffectSize::kLarge);
    CHECK(EffectSizeName(EffectSize::kNegligible) == "negligible");
    CHECK(EffectSizeName(EffectSize::kSmall) == "small");
    CHECK(EffectSizeName(EffectSize::kMedium) == "medium");
    CHECK(EffectSizeName(EffectSize::kLarge) == "large");

    CHECK(CliffsDelta({}, { 1 }).status == StatisticStatus::kTooFewSamples);
    CHECK(CliffsDelta({ 1 }, { kNan }).status
          == StatisticStatus::kNonFiniteInput);
    CHECK(CliffsDelta({ 1, 1 }, { 1 }).delta == 0.0);
}

TEST_CASE("Two-sample statistics match their definitions and are symmetric",
          "[canonique][benchmark][compare]")
{
    const auto result = ForAll(
        Trials(),
        Sides(),
        Sides(),
        [](const std::vector<int> &left, const std::vector<int> &right) {
            const std::vector<double> x = ToSamples(left);
            const std::vector<double> y = ToSamples(right);
            std::vector<double> turned = y;
            std::reverse(turned.begin(), turned.end());
            BootstrapOptions options;
            options.resamples = 100;

            const auto forward = MannWhitneyTest(x, y);
            const auto backward = MannWhitneyTest(y, x);
            const auto delta = CliffsDelta(x, y);
            const auto shift = HodgesLehmannShift(x, y, options);
            const auto reordered = HodgesLehmannShift(x, turned, options);
            const auto pairs = static_cast<double>(x.size() * y.size());

            return forward.u + backward.u == pairs
                   && forward.pValue == backward.pValue
                   && std::fabs(delta.delta - NaiveDelta(x, y)) < 1e-12
                   && delta.delta == -CliffsDelta(y, x).delta
                   && std::fabs(forward.u - (delta.delta + 1.0) * pairs / 2.0)
                          < 1e-9
                   && shift.shift == NaiveShift(x, y)
                   && shift.shift == -HodgesLehmannShift(y, x, options).shift
                   && reordered.shift == shift.shift
                   && (x.size() < 2 || y.size() < 2
                       || (reordered.lower == shift.lower
                           && reordered.upper == shift.upper
                           && shift.lower <= shift.upper));
        });

    INFO(result.Describe());
    CHECK(result.Status == PropertyStatus::kPassed);
}

TEST_CASE("The shift of uneven fractions is the median of the differences",
          "[canonique][benchmark][compare]")
{
    Canonique::Catch3::BenchmarkRandom random(11);
    const auto draw = [&random] {
        const double unit
            = static_cast<double>(random.Next() >> 11U) * 0x1.0p-53;
        return std::exp(8.0 * unit - 4.0);
    };
    BootstrapOptions options;
    options.resamples = 100;
    for (std::size_t round = 0; round < 50; ++round)
    {
        std::vector<double> x(1 + round % 9);
        std::vector<double> y(1 + round % 7);
        std::generate(x.begin(), x.end(), draw);
        std::generate(y.begin(), y.end(), draw);

        CHECK(HodgesLehmannShift(x, y, options).shift == NaiveShift(x, y));
    }
}

TEST_CASE("Two-sample statistics need no memory for every pair",
          "[canonique][benchmark][compare]")
{
    // Holding the pairs of these would take gigabytes.
    constexpr std::size_t kSize = 50000;
    const std::vector<double> x = Around(100.0, kSize - 1);
    const std::vector<double> y = Around(101.0, kSize - 1);
    BootstrapOptions options;
    options.resamples = 100;

    const auto delta = CliffsDelta(x, y);
    const auto test = MannWhitneyTest(x, y);
    const auto shift
        = HodgesLehmannShift(Around(100.0, 4999), Around(101.0, 4999), options);

    CHECK(delta.delta > 0.7);
    CHECK(test.pValue < 1e-10);
    CHECK_THAT(shift.shift, WithinRel(1.0, 1e-3));
    CHECK(shift.lower <= shift.shift);
    CHECK(shift.shift <= shift.upper);
}

TEST_CASE("The verdict weighs the interval against the smallest effect",
          "[canonique][benchmark][compare]")
{
    const std::vector<double> base = Around(100.0, 40);
    const ComparisonOptions options = FewResamples();

    const auto slower = CompareSamples(base, Around(110.0, 40), options);
    CHECK(slower.status == StatisticStatus::kOk);
    CHECK(slower.verdict == ComparisonVerdict::kSlower);
    CHECK(slower.shift.relativeLower > 0.03);
    CHECK(slower.cliffsDelta.delta == 1.0);

    const auto faster = CompareSamples(base, Around(90.0, 40), options);
    CHECK(faster.verdict == ComparisonVerdict::kFaster);

    // Every difference is certain, and too small to matter.
    const auto within = CompareSamples(base, Around(101.5, 40), options);
    CHECK(within.mannWhitney.pValue < 0.05);
    CHECK(within.verdict == ComparisonVerdict::kEquivalent);

    // The shift lies at the threshold itself.
    const auto close = CompareSamples(base, Around(103.0, 40), options);
    CHECK(close.shift.relativeLower < 0.03);
    CHECK(close.shift.relativeUpper > 0.03);
    CHECK(close.verdict == ComparisonVerdict::kUndecided);

    ComparisonOptions strict = options;
    strict.smallestEffect = 0.0;
    CHECK(CompareSamples(base, Around(101.5, 40), strict).verdict
          == ComparisonVerdict::kSlower);

    CHECK(ComparisonVerdictName(ComparisonVerdict::kFaster) == "faster");
    CHECK(ComparisonVerdictName(ComparisonVerdict::kSlower) == "slower");
    CHECK(ComparisonVerdictName(ComparisonVerdict::kEquivalent)
          == "equivalent");
    CHECK(ComparisonVerdictName(ComparisonVerdict::kUndecided) == "undecided");
}

TEST_CASE("The verdict needs enough samples and a significant difference",
          "[canonique][benchmark][compare]")
{
    const ComparisonOptions options = FewResamples();

    const auto few
        = CompareSamples({ 100, 101, 100 }, { 200, 201, 200 }, options);
    CHECK(few.status == StatisticStatus::kTooFewSamples);
    CHECK(few.verdict == ComparisonVerdict::kUndecided);
    CHECK(few.shift.shift == 100.0);

    // Allowed to judge two samples a side, it still finds nothing that four
    // of them could not show.
    ComparisonOptions eager = options;
    eager.minimumSamples = 2;
    const auto unsure = CompareSamples({ 100, 101 }, { 200, 201 }, eager);
    CHECK(unsure.status == StatisticStatus::kOk);
    CHECK(unsure.shift.relativeLower > 0.03);
    CHECK(unsure.verdict == ComparisonVerdict::kUndecided);

    // A coarse clock: no side varies, and the verdict still stands.
    const std::vector<double> low(10, 100.0);
    const std::vector<double> high(10, 110.0);
    const auto flat = CompareSamples(low, high, options);
    CHECK(flat.status == StatisticStatus::kOk);
    CHECK(flat.welch.status == StatisticStatus::kZeroVariance);
    CHECK(flat.verdict == ComparisonVerdict::kSlower);
    CHECK(CompareSamples(low, low, options).verdict
          == ComparisonVerdict::kEquivalent);

    const std::vector<double> nothing(10, 0.0);
    const auto unscaled = CompareSamples(nothing, high, options);
    CHECK(unscaled.verdict == ComparisonVerdict::kUndecided);
}

TEST_CASE("Comparisons report bad input", "[canonique][benchmark][compare]")
{
    CHECK(CompareSamples({}, {}).status == StatisticStatus::kTooFewSamples);

    std::vector<double> bad = BaselineTimes();
    bad.back() = kNan;
    const auto poisoned = CompareSamples(bad, SlowerTimes(), FewResamples());
    CHECK(poisoned.status == StatisticStatus::kNonFiniteInput);
    CHECK(poisoned.verdict == ComparisonVerdict::kUndecided);

    ComparisonOptions options;
    options.smallestEffect = -0.1;
    CHECK(CompareSamples(BaselineTimes(), SlowerTimes(), options).status
          == StatisticStatus::kInvalidArgument);
    options.smallestEffect = 0.03;
    options.bootstrap.confidence = 2.0;
    CHECK(CompareSamples(BaselineTimes(), SlowerTimes(), options).status
          == StatisticStatus::kInvalidArgument);
}
