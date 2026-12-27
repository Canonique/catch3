// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark/Stats.hpp>
#include <Progmasoft/Catch3/Matchers/FloatingPoint.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

// The samples are quantiles of known distributions, taken in a scrambled
// order, so that they are the same everywhere and carry no trend of their own.
// The Mann-Kendall numbers come from R 4.6: cor.test of the positions against
// the values with method = "kendall", exact = FALSE and continuity = TRUE.

namespace
{
    using Canonique::Catch3::DiagnoseSamples;
    using Canonique::Catch3::DiagnosisOptions;
    using Canonique::Catch3::StatisticStatus;
    using Catch::Matchers::WithinAbs;
    using Catch::Matchers::WithinRel;

    /// The quantile of (i + 0.5) / count, visiting i in a scrambled order.
    template<typename Quantile>
    [[nodiscard]] std::vector<double>
    Draw(std::size_t count, Quantile quantile)
    {
        std::vector<double> values;
        for (std::size_t index = 0; index < count; ++index)
        {
            // 3571 is a prime above every count used here.
            const std::size_t step = index * 3571 % count;
            values.push_back(quantile((static_cast<double>(step) + 0.5)
                                      / static_cast<double>(count)));
        }
        return values;
    }

    [[nodiscard]] double
    Logistic(double probability)
    {
        return std::log(probability / (1.0 - probability));
    }

    /// Two groups, the first holding `share` of the samples.
    [[nodiscard]] std::vector<double>
    TwoGroups(std::size_t count, double share, double first, double second)
    {
        return Draw(count, [=](double p) {
            return p < share ? first + Logistic(p / share)
                             : second + Logistic((p - share) / (1.0 - share));
        });
    }
} // namespace

TEST_CASE("One broad or skewed distribution is one mode",
          "[canonique][benchmark][diagnosis]")
{
    for (const std::size_t count : { 20U, 50U, 200U, 1000U })
    {
        INFO("samples: " << count);
        const auto symmetric = DiagnoseSamples(Draw(count, [](double p) {
            return 100.0 + 5.0 * Logistic(p);
        }));
        CHECK(symmetric.status == StatisticStatus::kOk);
        CHECK_FALSE(symmetric.multimodal);
        REQUIRE(symmetric.modes.size() == 1);
        CHECK_THAT(symmetric.modes[0], WithinAbs(100.0, 3.0));

        const auto skewed = DiagnoseSamples(Draw(count, [](double p) {
            return 100.0 - 10.0 * std::log(1.0 - p);
        }));
        CHECK_FALSE(skewed.multimodal);
        CHECK_FALSE(skewed.drifting);
    }
}

TEST_CASE("Separate groups of samples are several modes",
          "[canonique][benchmark][diagnosis]")
{
    const auto even = DiagnoseSamples(TwoGroups(100, 0.5, 100.0, 150.0));
    CHECK(even.multimodal);
    REQUIRE(even.modes.size() == 2);
    CHECK_THAT(even.modes[0], WithinAbs(100.0, 2.0));
    CHECK_THAT(even.modes[1], WithinAbs(150.0, 2.0));

    const auto uneven = DiagnoseSamples(TwoGroups(200, 0.8, 100.0, 140.0));
    REQUIRE(uneven.modes.size() == 2);
    CHECK_THAT(uneven.modes[1], WithinAbs(140.0, 2.0));

    const auto three = DiagnoseSamples(Draw(300, [](double p) {
        const double group = std::floor(3.0 * p);
        return 100.0 + 50.0 * group + Logistic(3.0 * p - group);
    }));
    CHECK(three.modes.size() == 3);
}

TEST_CASE("A few far samples are not a mode",
          "[canonique][benchmark][diagnosis]")
{
    const auto outlying = DiagnoseSamples(TwoGroups(200, 0.95, 100.0, 200.0));
    CHECK_FALSE(outlying.multimodal);
    REQUIRE(outlying.modes.size() == 1);
    CHECK_THAT(outlying.modes[0], WithinAbs(100.0, 2.0));

    std::vector<double> spiked = Draw(100, [](double p) {
        return 100.0 + Logistic(p);
    });
    spiked[10] = 1e9;
    spiked[60] = 5e4;
    const auto spikes = DiagnoseSamples(spiked);
    CHECK_FALSE(spikes.multimodal);
    REQUIRE(spikes.modes.size() == 1);
    CHECK_THAT(spikes.modes[0], WithinAbs(100.0, 2.0));
}

TEST_CASE("Extreme samples do not hide the modes of the rest",
          "[canonique][benchmark][diagnosis]")
{
    // Not positive, so looked at on a linear scale, where a far sample would
    // stretch the grid the most.
    std::vector<double> values = TwoGroups(40, 0.5, -100.0, -50.0);
    values[3] = 1e12;
    CHECK(DiagnoseSamples(values).modes.size() == 2);

    // Scaled by the largest of them, the others come close to nothing.
    values[3] = -std::numeric_limits<double>::max();
    const auto extreme = DiagnoseSamples(values);
    CHECK(extreme.status == StatisticStatus::kOk);
    CHECK_FALSE(extreme.modes.empty());

    std::vector<double> ticks = Draw(21, [](double p) {
        return 1000.0 * p;
    });
    ticks[0] = -std::numeric_limits<double>::max();
    CHECK_FALSE(DiagnoseSamples(ticks).modes.empty());
}

TEST_CASE("The granularity keeps a coarse grid from looking like modes",
          "[canonique][benchmark][diagnosis]")
{
    std::vector<double> ticks;
    ticks.reserve(90);
    for (int index = 0; index < 90; ++index)
    {
        ticks.push_back(1000.0 + 100.0 * (index * 7 % 3));
    }

    CHECK(DiagnoseSamples(ticks).multimodal);

    DiagnosisOptions options;
    options.granularity = 100.0;
    const auto known = DiagnoseSamples(ticks, options);
    CHECK_FALSE(known.multimodal);
    CHECK(known.modes.size() == 1);
}

TEST_CASE("A trend over the samples is drift",
          "[canonique][benchmark][diagnosis]")
{
    const std::vector<double> rising{ 100, 101, 99,  102, 101, 103, 104, 102,
                                      105, 104, 106, 105, 107, 108, 106, 109,
                                      108, 110, 111, 109, 112, 112 };

    const auto up = DiagnoseSamples(rising);
    CHECK(up.status == StatisticStatus::kOk);
    CHECK(up.drifting);
    CHECK_THAT(up.driftScore, WithinRel(5.6010325611325369, 1e-10));
    CHECK_THAT(up.driftPValue, WithinRel(2.130787029712264e-08, 1e-8));
    CHECK_THAT(up.driftRelativeChange, WithinRel(0.085308056872037921, 1e-10));

    const std::vector<double> falling(rising.rbegin(), rising.rend());
    const auto down = DiagnoseSamples(falling);
    CHECK(down.drifting);
    CHECK_THAT(down.driftScore, WithinRel(-5.6010325611325369, 1e-10));

    // The same trend is not worth reporting when more than it is asked for.
    DiagnosisOptions options;
    options.driftSmallestChange = 0.2;
    const auto mild = DiagnoseSamples(rising, options);
    CHECK(mild.driftPValue < 0.01);
    CHECK_FALSE(mild.drifting);
}

TEST_CASE("Samples without a trend do not drift",
          "[canonique][benchmark][diagnosis]")
{
    const auto scrambled = DiagnoseSamples(Draw(100, [](double p) {
        return 100.0 + 20.0 * p;
    }));

    CHECK_FALSE(scrambled.drifting);
    CHECK(scrambled.driftPValue > 0.05);
}

TEST_CASE("Diagnoses have defined degenerate cases",
          "[canonique][benchmark][diagnosis]")
{
    const std::vector<double> few(19, 1.0);
    CHECK(DiagnoseSamples(few).status == StatisticStatus::kTooFewSamples);
    CHECK(DiagnoseSamples({}).status == StatisticStatus::kTooFewSamples);

    std::vector<double> equal(20, 7.0);
    const auto flat = DiagnoseSamples(equal);
    CHECK(flat.status == StatisticStatus::kZeroVariance);
    CHECK_FALSE(flat.multimodal);
    CHECK_FALSE(flat.drifting);
    REQUIRE(flat.modes.size() == 1);
    CHECK(flat.modes[0] == 7.0);

    // All but one equal: the quartiles and most percentiles coincide.
    equal.back() = 8.0;
    const auto spike = DiagnoseSamples(equal);
    CHECK(spike.status == StatisticStatus::kOk);
    CHECK_FALSE(spike.multimodal);

    // All but one equal and that one an ulp away: the range of the density
    // estimate rounds to nothing.
    std::vector<double> ulp(200, -1.0);
    ulp[7] = std::nextafter(-1.0, -2.0);
    const auto narrow = DiagnoseSamples(ulp);
    CHECK(narrow.status == StatisticStatus::kOk);
    REQUIRE(narrow.modes.size() == 1);
    CHECK(narrow.modes[0] == -1.0);

    equal.back() = std::numeric_limits<double>::infinity();
    CHECK(DiagnoseSamples(equal).status == StatisticStatus::kNonFiniteInput);

    DiagnosisOptions options;
    options.granularity = -1.0;
    CHECK(DiagnoseSamples(few, options).status
          == StatisticStatus::kInvalidArgument);
    options.granularity = 0.0;
    options.driftSignificance = 2.0;
    CHECK(DiagnoseSamples(few, options).status
          == StatisticStatus::kInvalidArgument);
}
