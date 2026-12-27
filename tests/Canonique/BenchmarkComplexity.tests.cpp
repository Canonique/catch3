// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark/Complexity.hpp>
#include <Progmasoft/Catch3/Matchers/FloatingPoint.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

// The expected fits come from R 4.6: lm(times ~ 0 + curve), with R^2 and the
// RMS worked out from its residuals around the mean of the times.

using Canonique::Catch3::ComplexityClass;
using Canonique::Catch3::ComplexityCurve;
using Canonique::Catch3::ComplexityName;
using Canonique::Catch3::ComplexityReport;
using Canonique::Catch3::FitComplexity;
using Canonique::Catch3::StatisticStatus;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace
{
    [[nodiscard]] std::vector<std::uint64_t>
    Sizes()
    {
        return { 8, 16, 64, 256, 1024, 4096 };
    }

    struct Expected final
    {
        ComplexityClass complexity;
        double constant;
        double rSquared;
        double rmsResidual;
    };

    [[nodiscard]] const Canonique::Catch3::ComplexityFit &
    FitOf(const ComplexityReport &report, ComplexityClass complexity)
    {
        return report.fits[static_cast<std::size_t>(complexity)];
    }
} // namespace

TEST_CASE("Complexity fits agree with R", "[canonique][benchmark][complexity]")
{
    const std::vector<double> times{ 55, 130, 800, 4200, 20000, 100500 };
    const std::vector<Expected> expected{
        { ComplexityClass::kConstant,
          20947.500000000011,
          0.0,
          36253.191554905432 },
        { ComplexityClass::kLogarithmic,
          3916.2195121951218,
          0.38379081232362022,
          28458.390242655187 },
        { ComplexityClass::kLinear,
          24.210053518870183,
          0.99627471648138621,
          2212.7171975929568 },
        { ComplexityClass::kLinearithmic,
          2.0408883695721682,
          0.99989309091488809,
          374.84657954215066 },
        { ComplexityClass::kQuadratic,
          0.0060420678829343358,
          0.97431280583477253,
          5810.3805852937903 },
        { ComplexityClass::kCubic,
          1.4666717582832913e-06,
          0.95464437877796671,
          7720.7911646629891 },
    };

    const ComplexityReport report = FitComplexity(Sizes(), times);

    CHECK(report.status == StatisticStatus::kOk);
    CHECK(report.best == ComplexityClass::kLinearithmic);
    for (const Expected &want : expected)
    {
        INFO(ComplexityName(want.complexity));
        const auto &fit = FitOf(report, want.complexity);
        CHECK(fit.complexity == want.complexity);
        CHECK(fit.fitted);
        CHECK_THAT(fit.constant, WithinRel(want.constant, 1e-10));
        CHECK_THAT(fit.rSquared, WithinAbs(want.rSquared, 1e-10));
        CHECK_THAT(fit.rmsResidual, WithinRel(want.rmsResidual, 1e-10));
    }
}

TEST_CASE("Exact growth is recognised", "[canonique][benchmark][complexity]")
{
    for (std::size_t index = 0;
         index < Canonique::Catch3::kComplexityClassCount;
         ++index)
    {
        const auto complexity = static_cast<ComplexityClass>(index);
        const std::vector<std::uint64_t> sizes = Sizes();
        std::vector<double> times;
        times.reserve(sizes.size());
        for (const std::uint64_t size : sizes)
        {
            times.push_back(2.5 * ComplexityCurve(complexity, size));
        }

        const ComplexityReport report = FitComplexity(Sizes(), times);

        INFO(ComplexityName(complexity));
        CHECK(report.best == complexity);
        CHECK_THAT(FitOf(report, complexity).constant, WithinRel(2.5, 1e-12));
    }
}

TEST_CASE("The curves and their names", "[canonique][benchmark][complexity]")
{
    CHECK(ComplexityCurve(ComplexityClass::kConstant, 0) == 1.0);
    CHECK(ComplexityCurve(ComplexityClass::kLogarithmic, 0) == 0.0);
    CHECK(ComplexityCurve(ComplexityClass::kLogarithmic, 1) == 0.0);
    CHECK(ComplexityCurve(ComplexityClass::kLogarithmic, 8) == 3.0);
    CHECK(ComplexityCurve(ComplexityClass::kLinear, 0) == 0.0);
    CHECK(ComplexityCurve(ComplexityClass::kLinearithmic, 0) == 0.0);
    CHECK(ComplexityCurve(ComplexityClass::kLinearithmic, 8) == 24.0);
    CHECK(ComplexityCurve(ComplexityClass::kQuadratic, 8) == 64.0);
    CHECK(ComplexityCurve(ComplexityClass::kCubic, 8) == 512.0);
    CHECK(ComplexityName(ComplexityClass::kConstant) == "O(1)");
    CHECK(ComplexityName(ComplexityClass::kLogarithmic) == "O(log N)");
    CHECK(ComplexityName(ComplexityClass::kLinear) == "O(N)");
    CHECK(ComplexityName(ComplexityClass::kLinearithmic) == "O(N log N)");
    CHECK(ComplexityName(ComplexityClass::kQuadratic) == "O(N^2)");
    CHECK(ComplexityName(ComplexityClass::kCubic) == "O(N^3)");
}

TEST_CASE("Complexity fits have defined degenerate cases",
          "[canonique][benchmark][complexity]")
{
    CHECK(FitComplexity({}, {}).status == StatisticStatus::kTooFewSamples);
    CHECK(FitComplexity({ 1, 2, 2, 1 }, { 1, 2, 2, 1 }).status
          == StatisticStatus::kTooFewSamples);
    CHECK(FitComplexity({ 1, 2, 3 }, { 1, 2 }).status
          == StatisticStatus::kInvalidArgument);
    CHECK(FitComplexity({ 1, 2, 3 },
                        { 1, 2, std::numeric_limits<double>::infinity() })
              .status
          == StatisticStatus::kNonFiniteInput);

    // Equal times: O(1), and no R^2.
    const auto flat = FitComplexity({ 1, 10, 100 }, { 0.1, 0.1, 0.1 });
    CHECK(flat.status == StatisticStatus::kOk);
    CHECK(flat.best == ComplexityClass::kConstant);
    CHECK(std::isnan(FitOf(flat, ComplexityClass::kConstant).rSquared));

    const auto nothing = FitComplexity({ 1, 10, 100 }, { 0, 0, 0 });
    CHECK(nothing.best == ComplexityClass::kConstant);

    // Sizes 0 and 1 are allowed.
    const auto tiny = FitComplexity({ 0, 1, 2 }, { 0, 3, 6 });
    CHECK(tiny.status == StatisticStatus::kOk);
    CHECK(tiny.best == ComplexityClass::kLinear);
    CHECK_THAT(FitOf(tiny, ComplexityClass::kLinear).constant,
               WithinRel(3.0, 1e-12));
}

TEST_CASE("Complexity fits do not overflow on huge numbers",
          "[canonique][benchmark][complexity]")
{
    constexpr auto kLargest = std::numeric_limits<std::uint64_t>::max();
    const auto report = FitComplexity({ kLargest / 4, kLargest / 2, kLargest },
                                      { 1e300, 2e300, 4e300 });

    CHECK(report.status == StatisticStatus::kOk);
    CHECK(report.best == ComplexityClass::kLinear);
    CHECK_THAT(FitOf(report, ComplexityClass::kLinear).constant,
               WithinRel(4e300 / static_cast<double>(kLargest), 1e-9));
    CHECK(std::isfinite(FitOf(report, ComplexityClass::kCubic).rmsResidual));
}
