// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark/Stats.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include "BenchmarkMath.hpp"

namespace Canonique::Catch3
{
    namespace
    {
        /// The median of `values`, which this reorders.
        [[nodiscard]] double
        MedianInPlace(std::vector<double> &values) noexcept
        {
            const auto half = static_cast<std::ptrdiff_t>(values.size() / 2U);
            std::nth_element(values.begin(),
                             values.begin() + half,
                             values.end());
            const double upper = values[values.size() / 2U];
            if (values.size() % 2U != 0U)
            {
                return upper;
            }
            const double lower
                = *std::max_element(values.begin(), values.begin() + half);
            return lower + 0.5 * (upper - lower);
        }

        [[nodiscard]] double
        SumOf(const std::vector<double> &values) noexcept
        {
            double sum = 0.0;
            for (const double value : values)
            {
                sum += value;
            }
            return sum;
        }

        /// The statistic with each sample left out in turn.
        [[nodiscard]] std::vector<double>
        Jackknife(const std::vector<double> &sorted,
                  BootstrapStatistic statistic)
        {
            const std::size_t count = sorted.size();
            std::vector<double> estimates(count);
            if (statistic == BootstrapStatistic::kMean)
            {
                const double sum = SumOf(sorted);
                for (std::size_t left = 0; left < count; ++left)
                {
                    estimates[left] = (sum - sorted[left])
                                      / static_cast<double>(count - 1U);
                }
                return estimates;
            }
            const std::size_t remaining = count - 1U;
            for (std::size_t left = 0; left < count; ++left)
            {
                // The element at `index` of the sorted samples without `left`.
                const auto at = [&sorted, left](std::size_t index) {
                    return sorted[index < left ? index : index + 1U];
                };
                const double upper = at(remaining / 2U);
                const double lower
                    = remaining % 2U != 0U ? upper : at(remaining / 2U - 1U);
                estimates[left] = lower + 0.5 * (upper - lower);
            }
            return estimates;
        }

        /// How fast the standard error changes with the value estimated: the
        /// scaled skewness of the jackknife estimates.
        [[nodiscard]] double
        Acceleration(const std::vector<double> &jackknife) noexcept
        {
            const double mean
                = SumOf(jackknife) / static_cast<double>(jackknife.size());
            double largest = 0.0;
            for (const double estimate : jackknife)
            {
                largest = std::max(largest, std::fabs(mean - estimate));
            }
            if (!(largest > 0.0))
            {
                return 0.0;
            }
            double squares = 0.0;
            double cubes = 0.0;
            for (const double estimate : jackknife)
            {
                // Relative to the largest one, so that tiny deviations do not
                // underflow; the result does not depend on their scale.
                const double deviation = (mean - estimate) / largest;
                squares += deviation * deviation;
                cubes += deviation * deviation * deviation;
            }
            return cubes / (6.0 * squares * std::sqrt(squares));
        }

        /// The level at which to read the resampled estimates for the normal
        /// deviate `z`.
        [[nodiscard]] double
        AdjustedLevel(double z, double bias, double acceleration) noexcept
        {
            const double shifted = bias + z;
            const double divisor = 1.0 - acceleration * shifted;
            if (!(divisor > 0.0))
            {
                return shifted > 0.0 ? 1.0 : 0.0;
            }
            return Detail::NormalCdf(bias + shifted / divisor);
        }
    } // namespace

    ConfidenceInterval
    BootstrapInterval(const std::vector<double> &samples,
                      BootstrapStatistic statistic,
                      const BootstrapOptions &options)
    {
        ConfidenceInterval interval;
        if (!(options.confidence > 0.0 && options.confidence < 1.0)
            || options.resamples < 100U)
        {
            interval.status = StatisticStatus::kInvalidArgument;
            return interval;
        }
        if (!Detail::AllFinite(samples))
        {
            interval.status = StatisticStatus::kNonFiniteInput;
            return interval;
        }
        if (samples.empty())
        {
            return interval;
        }
        const int exponent = Detail::ScaleExponent(samples);
        // Sorted, so that the result does not depend on the order given.
        std::vector<double> sorted = Detail::ScaleDown(samples, exponent);
        std::sort(sorted.begin(), sorted.end());
        const std::size_t count = sorted.size();
        const auto unscaled = [exponent](double value) {
            return Detail::ScaleUp(value, exponent);
        };
        const bool constant = Detail::SameValue(sorted.front(), sorted.back());
        double estimate = 0.0;
        if (constant)
        {
            estimate = sorted.front();
        }
        else if (statistic == BootstrapStatistic::kMean)
        {
            estimate = SumOf(sorted) / static_cast<double>(count);
        }
        else
        {
            estimate = Detail::SortedQuantile(sorted, 0.5);
        }
        interval.estimate = unscaled(estimate);
        if (count < 2U)
        {
            return interval;
        }
        if (constant)
        {
            interval.status = StatisticStatus::kZeroVariance;
            interval.lower = interval.estimate;
            interval.upper = interval.estimate;
            return interval;
        }

        BenchmarkRandom random(options.seed);
        std::vector<double> resample(count);
        std::vector<double> replicates;
        replicates.reserve(options.resamples);
        std::size_t below = 0;
        std::size_t notAbove = 0;
        for (std::size_t round = 0; round < options.resamples; ++round)
        {
            for (double &value : resample)
            {
                value = sorted[static_cast<std::size_t>(random.Below(count))];
            }
            const double replicate
                = statistic == BootstrapStatistic::kMean
                      ? SumOf(resample) / static_cast<double>(count)
                      : MedianInPlace(resample);
            below += replicate < estimate ? 1U : 0U;
            notAbove += replicate <= estimate ? 1U : 0U;
            replicates.push_back(replicate);
        }
        std::sort(replicates.begin(), replicates.end());

        // The share below the estimate, ties counting half. A share of 0 or 1
        // would give an infinite correction, so half a resample is left.
        const auto rounds = static_cast<double>(options.resamples);
        const double share
            = std::clamp(static_cast<double>(below + notAbove) / (2.0 * rounds),
                         0.5 / rounds,
                         1.0 - 0.5 / rounds);
        const double bias = Detail::NormalQuantile(share);
        const double acceleration = Acceleration(Jackknife(sorted, statistic));
        const double tail
            = Detail::NormalQuantile(0.5 * (1.0 - options.confidence));

        interval.status = StatisticStatus::kOk;
        interval.biasCorrection = bias;
        interval.acceleration = acceleration;
        interval.lower = unscaled(
            Detail::SortedQuantile(replicates,
                                   AdjustedLevel(tail, bias, acceleration)));
        interval.upper = unscaled(
            Detail::SortedQuantile(replicates,
                                   AdjustedLevel(-tail, bias, acceleration)));
        return interval;
    }
} // namespace Canonique::Catch3
