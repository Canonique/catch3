// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark/Stats.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <vector>

#include "BenchmarkMath.hpp"

namespace Canonique::Catch3
{
    namespace Detail
    {
        bool
        AllFinite(const std::vector<double> &values) noexcept
        {
            return std::all_of(values.begin(), values.end(), [](double value) {
                return std::isfinite(value);
            });
        }

        int
        ScaleExponent(const std::vector<double> &values) noexcept
        {
            double largest = 0.0;
            for (const double value : values)
            {
                largest = std::max(largest, std::fabs(value));
            }
            int exponent = 0;
            static_cast<void>(std::frexp(largest, &exponent));
            return exponent;
        }

        std::vector<double>
        ScaleDown(const std::vector<double> &values, int exponent)
        {
            std::vector<double> scaled;
            scaled.reserve(values.size());
            for (const double value : values)
            {
                scaled.push_back(std::ldexp(value, -exponent));
            }
            return scaled;
        }

        double
        ScaleUp(double value, int exponent) noexcept
        {
            return std::ldexp(value, exponent);
        }

        double
        SortedQuantile(const std::vector<double> &sorted,
                       double fraction) noexcept
        {
            const double position
                = static_cast<double>(sorted.size() - 1U) * fraction;
            const auto below = static_cast<std::size_t>(position);
            if (below + 1U >= sorted.size())
            {
                return sorted.back();
            }
            const double weight = position - static_cast<double>(below);
            return sorted[below]
                   + weight * (sorted[below + 1U] - sorted[below]);
        }

        Moments
        ComputeMoments(const std::vector<double> &values) noexcept
        {
            const auto extremes
                = std::minmax_element(values.begin(), values.end());
            if (SameValue(*extremes.first, *extremes.second))
            {
                // The rounded mean of equal values need not equal them.
                return { *extremes.first, 0.0 };
            }
            const auto count = static_cast<double>(values.size());
            double sum = 0.0;
            for (const double value : values)
            {
                sum += value;
            }
            const double mean = sum / count;
            double squares = 0.0;
            double residual = 0.0;
            for (const double value : values)
            {
                const double difference = value - mean;
                squares += difference * difference;
                residual += difference;
            }
            // The second term takes out the rounding error of the mean.
            const double corrected = squares - residual * residual / count;
            return { mean, std::max(0.0, corrected) / (count - 1.0) };
        }

        double
        NormalCdf(double z) noexcept
        {
            return 0.5 * std::erfc(-z / std::sqrt(2.0));
        }

        double
        NormalQuantile(double probability) noexcept
        {
            if (probability > 0.5)
            {
                return -NormalQuantile(1.0 - probability);
            }
            if (SameValue(probability, 0.5))
            {
                return 0.0;
            }
            // Bisection: the distribution function is monotone, and no double
            // above 0 has its quantile below -40.
            double low = -40.0;
            double high = 0.0;
            for (int step = 0; step < 100; ++step)
            {
                const double middle = 0.5 * (low + high);
                if (NormalCdf(middle) < probability)
                {
                    low = middle;
                }
                else
                {
                    high = middle;
                }
            }
            return 0.5 * (low + high);
        }
    } // namespace Detail

    namespace
    {
        /// Below this many samples the quartiles are interpolations between
        /// almost every sample, and no sample can lie far outside them.
        constexpr std::size_t kMinimumOutlierSamples = 4;

        /// The share of a normal distribution below its upper quartile, which
        /// makes the MAD comparable with a standard deviation.
        constexpr double kModifiedZFactor = 0.6745;
        /// The same for the mean absolute deviation: sqrt(pi / 2).
        constexpr double kMeanDeviationFactor = 1.253314;

        [[nodiscard]] OutlierClass
        ClassifyAgainstFences(double value,
                              const OutlierReport &report) noexcept
        {
            if (value < report.lowerOuterFence)
            {
                return OutlierClass::kLowSevere;
            }
            if (value < report.lowerInnerFence)
            {
                return OutlierClass::kLowMild;
            }
            if (value > report.upperOuterFence)
            {
                return OutlierClass::kHighSevere;
            }
            if (value > report.upperInnerFence)
            {
                return OutlierClass::kHighMild;
            }
            return OutlierClass::kNone;
        }

        void
        CountClass(OutlierReport &report, OutlierClass outlier) noexcept
        {
            switch (outlier)
            {
                case OutlierClass::kLowSevere:
                    ++report.lowSevere;
                    break;
                case OutlierClass::kLowMild:
                    ++report.lowMild;
                    break;
                case OutlierClass::kHighMild:
                    ++report.highMild;
                    break;
                case OutlierClass::kHighSevere:
                    ++report.highSevere;
                    break;
                case OutlierClass::kNone:
                    break;
            }
        }

        [[nodiscard]] std::vector<double>
        DistancesTo(const std::vector<double> &values, double centre)
        {
            std::vector<double> distances;
            distances.reserve(values.size());
            for (const double value : values)
            {
                distances.push_back(std::fabs(value - centre));
            }
            std::sort(distances.begin(), distances.end());
            return distances;
        }
    } // namespace

    std::string_view
    StatisticStatusName(StatisticStatus status) noexcept
    {
        switch (status)
        {
            case StatisticStatus::kOk:
                return "ok";
            case StatisticStatus::kTooFewSamples:
                return "too few samples";
            case StatisticStatus::kNonFiniteInput:
                return "non-finite input";
            case StatisticStatus::kZeroVariance:
                return "zero variance";
            case StatisticStatus::kInvalidArgument:
                return "invalid argument";
        }
        return "unknown";
    }

    std::uint64_t
    BenchmarkRandom::Next() noexcept
    {
        state_ += 0x9E3779B97F4A7C15ULL;
        std::uint64_t mixed = state_;
        mixed = (mixed ^ (mixed >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        mixed = (mixed ^ (mixed >> 27U)) * 0x94D049BB133111EBULL;
        return mixed ^ (mixed >> 31U);
    }

    std::uint64_t
    BenchmarkRandom::Below(std::uint64_t bound) noexcept
    {
        if (bound == 0)
        {
            return 0;
        }
        // 2^64 mod bound: rejecting that many of the lowest numbers leaves a
        // multiple of `bound`, so that the remainder is not biased.
        const std::uint64_t rejected = (std::uint64_t{ 0 } - bound) % bound;
        std::uint64_t number = Next();
        while (number < rejected)
        {
            number = Next();
        }
        return number % bound;
    }

    SampleSummary
    SummarizeSamples(const std::vector<double> &samples)
    {
        SampleSummary summary;
        summary.count = samples.size();
        if (!Detail::AllFinite(samples))
        {
            summary.status = StatisticStatus::kNonFiniteInput;
            return summary;
        }
        if (samples.empty())
        {
            return summary;
        }
        const int exponent = Detail::ScaleExponent(samples);
        std::vector<double> sorted = Detail::ScaleDown(samples, exponent);
        std::sort(sorted.begin(), sorted.end());
        const auto unscaled = [exponent](double value) {
            return Detail::ScaleUp(value, exponent);
        };
        const Detail::Moments moments = Detail::ComputeMoments(sorted);
        const double median = Detail::SortedQuantile(sorted, 0.5);
        const double lower = Detail::SortedQuantile(sorted, 0.25);
        const double upper = Detail::SortedQuantile(sorted, 0.75);

        summary.status = StatisticStatus::kOk;
        // Not through the scale, in which a tiny sample beside a huge one is 0.
        const auto extremes
            = std::minmax_element(samples.begin(), samples.end());
        summary.minimum = *extremes.first;
        summary.maximum = *extremes.second;
        summary.mean = unscaled(moments.mean);
        if (sorted.size() > 1U)
        {
            summary.standardDeviation = unscaled(std::sqrt(moments.variance));
        }
        summary.median = unscaled(median);
        summary.lowerQuartile = unscaled(lower);
        summary.upperQuartile = unscaled(upper);
        summary.percentile90 = unscaled(Detail::SortedQuantile(sorted, 0.90));
        summary.percentile95 = unscaled(Detail::SortedQuantile(sorted, 0.95));
        summary.percentile99 = unscaled(Detail::SortedQuantile(sorted, 0.99));
        summary.percentile999 = unscaled(Detail::SortedQuantile(sorted, 0.999));
        summary.medianAbsoluteDeviation = unscaled(
            Detail::SortedQuantile(DistancesTo(sorted, median), 0.5));
        summary.interquartileRange = unscaled(upper - lower);
        return summary;
    }

    double
    Percentile(const std::vector<double> &samples, double percent)
    {
        if (samples.empty() || !Detail::AllFinite(samples)
            || !(percent >= 0.0 && percent <= 100.0))
        {
            return std::numeric_limits<double>::quiet_NaN();
        }
        const int exponent = Detail::ScaleExponent(samples);
        std::vector<double> sorted = Detail::ScaleDown(samples, exponent);
        std::sort(sorted.begin(), sorted.end());
        return Detail::ScaleUp(Detail::SortedQuantile(sorted, percent / 100.0),
                               exponent);
    }

    OutlierReport
    ClassifyOutliers(const std::vector<double> &samples)
    {
        OutlierReport report;
        if (!Detail::AllFinite(samples))
        {
            report.status = StatisticStatus::kNonFiniteInput;
            return report;
        }
        if (samples.size() < kMinimumOutlierSamples)
        {
            return report;
        }
        const int exponent = Detail::ScaleExponent(samples);
        const std::vector<double> values = Detail::ScaleDown(samples, exponent);
        std::vector<double> sorted = values;
        std::sort(sorted.begin(), sorted.end());
        const double median = Detail::SortedQuantile(sorted, 0.5);
        const double lower = Detail::SortedQuantile(sorted, 0.25);
        const double upper = Detail::SortedQuantile(sorted, 0.75);
        const double range = upper - lower;

        const std::vector<double> distances = DistancesTo(values, median);
        const double deviation = Detail::SortedQuantile(distances, 0.5);
        double divisor = deviation / kModifiedZFactor;
        if (!(deviation > 0.0))
        {
            double sum = 0.0;
            for (const double distance : distances)
            {
                sum += distance;
            }
            divisor = kMeanDeviationFactor * sum
                      / static_cast<double>(distances.size());
        }

        report.status = Detail::SameValue(sorted.front(), sorted.back())
                            ? StatisticStatus::kZeroVariance
                            : StatisticStatus::kOk;
        report.lowerOuterFence = lower - 3.0 * range;
        report.lowerInnerFence = lower - 1.5 * range;
        report.upperInnerFence = upper + 1.5 * range;
        report.upperOuterFence = upper + 3.0 * range;
        report.tukeyClasses.reserve(values.size());
        report.modifiedZScores.reserve(values.size());
        for (const double value : values)
        {
            const OutlierClass outlier = ClassifyAgainstFences(value, report);
            report.tukeyClasses.push_back(outlier);
            CountClass(report, outlier);
            const double score
                = divisor > 0.0 ? (value - median) / divisor : 0.0;
            report.modifiedZScores.push_back(score);
            if (std::fabs(score) > kModifiedZThreshold)
            {
                ++report.modifiedZOutliers;
            }
        }
        for (double *fence : { &report.lowerOuterFence,
                               &report.lowerInnerFence,
                               &report.upperInnerFence,
                               &report.upperOuterFence })
        {
            *fence = Detail::ScaleUp(*fence, exponent);
        }
        return report;
    }
} // namespace Canonique::Catch3
