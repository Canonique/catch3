// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark/Stats.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

#include "BenchmarkMath.hpp"

namespace Canonique::Catch3
{
    namespace
    {
        /// The largest side for which the distribution of U is counted out.
        constexpr std::size_t kLargestExactSide = 50;

        /// In how many of all pairs the candidate sample is larger, and in how
        /// many it is smaller.
        struct PairCounts final
        {
            std::uint64_t greater = 0;
            std::uint64_t smaller = 0;
        };

        /// Count over two sorted sides in linear time.
        [[nodiscard]] PairCounts
        CountPairs(const std::vector<double> &baseline,
                   const std::vector<double> &candidate) noexcept
        {
            PairCounts counts;
            std::size_t below = 0;
            std::size_t notAbove = 0;
            for (const double value : candidate)
            {
                while (below < baseline.size() && baseline[below] < value)
                {
                    ++below;
                }
                while (notAbove < baseline.size()
                       && baseline[notAbove] <= value)
                {
                    ++notAbove;
                }
                counts.greater += below;
                counts.smaller += baseline.size() - notAbove;
            }
            return counts;
        }

        /// The sum of t^3 - t over the groups of t equal values of both sides.
        [[nodiscard]] double
        TieTerm(const std::vector<double> &baseline,
                const std::vector<double> &candidate)
        {
            std::vector<double> pooled;
            pooled.reserve(baseline.size() + candidate.size());
            std::merge(baseline.begin(),
                       baseline.end(),
                       candidate.begin(),
                       candidate.end(),
                       std::back_inserter(pooled));
            double term = 0.0;
            std::size_t start = 0;
            for (std::size_t index = 1; index <= pooled.size(); ++index)
            {
                if (index == pooled.size()
                    || !Detail::SameValue(pooled[index], pooled[start]))
                {
                    const auto size = static_cast<double>(index - start);
                    term += size * size * size - size;
                    start = index;
                }
            }
            return term;
        }

        /// P(U <= bound) under the null hypothesis, without ties. The
        /// arrangements with U = u are the partitions of u into at most
        /// `smaller` parts, none above `larger`.
        [[nodiscard]] double
        ExactLowerTail(std::size_t smaller,
                       std::size_t larger,
                       std::size_t bound)
        {
            // ways[k][u]: partitions of u into exactly k non-zero parts.
            std::vector<std::vector<double>> ways(
                smaller + 1U,
                std::vector<double>(bound + 1U, 0.0));
            ways[0][0] = 1.0;
            for (std::size_t part = 1; part <= larger; ++part)
            {
                for (std::size_t parts = 1; parts <= smaller; ++parts)
                {
                    for (std::size_t u = part; u <= bound; ++u)
                    {
                        ways[parts][u] += ways[parts - 1U][u - part];
                    }
                }
            }
            double tail = 0.0;
            for (const auto &row : ways)
            {
                for (const double count : row)
                {
                    tail += count;
                }
            }
            double arrangements = 1.0;
            for (std::size_t index = 1; index <= smaller; ++index)
            {
                arrangements *= static_cast<double>(larger + index)
                                / static_cast<double>(index);
            }
            return tail / arrangements;
        }

        /// The continued fraction of the incomplete beta function (DLMF
        /// 8.17.22), by Lentz's method.
        [[nodiscard]] double
        BetaFraction(double a, double b, double x) noexcept
        {
            // Static, because MSVC wants a local constant captured.
            static constexpr double kTiny = 1e-300;
            const auto kept = [](double value) {
                return std::fabs(value) < kTiny ? kTiny : value;
            };
            double numerator = 1.0;
            double denominator = 1.0 / kept(1.0 - (a + b) * x / (a + 1.0));
            double fraction = denominator;
            for (int step = 1; step <= 100000; ++step)
            {
                const auto m = static_cast<double>(step);
                const double twice = 2.0 * m;
                double term
                    = m * (b - m) * x / ((a + twice - 1.0) * (a + twice));
                denominator = 1.0 / kept(1.0 + term * denominator);
                numerator = kept(1.0 + term / numerator);
                fraction *= denominator * numerator;

                term = -(a + m) * (a + b + m) * x
                       / ((a + twice) * (a + twice + 1.0));
                denominator = 1.0 / kept(1.0 + term * denominator);
                numerator = kept(1.0 + term / numerator);
                const double change = denominator * numerator;
                fraction *= change;
                if (std::fabs(change - 1.0) < 1e-15)
                {
                    break;
                }
            }
            return fraction;
        }

        /// P(|T| >= |t|) for Student's t distribution: the regularized
        /// incomplete beta function I_x(df/2, 1/2) at x = df / (df + t^2).
        [[nodiscard]] double
        StudentTwoSided(double t, double degrees) noexcept
        {
            const double square = t * t;
            if (std::isinf(square))
            {
                return 0.0;
            }
            const double x = degrees / (degrees + square);
            // 1 - x, without the loss of digits of the subtraction.
            const double rest = square / (degrees + square);
            if (!(rest > 0.0))
            {
                return 1.0;
            }
            const double a = 0.5 * degrees;
            constexpr double kHalf = 0.5;
            const double front = std::exp(
                std::lgamma(a + kHalf) - std::lgamma(a) - std::lgamma(kHalf)
                + a * std::log(x) + kHalf * std::log(rest));
            if (x < (a + 1.0) / (a + kHalf + 2.0))
            {
                return front * BetaFraction(a, kHalf, x) / a;
            }
            return 1.0 - front * BetaFraction(kHalf, a, rest) / kHalf;
        }

        /// Doubles in their numeric order as integers, so that a bisection
        /// can step through them one by one. Both zeros become 0.
        [[nodiscard]] std::int64_t
        OrderKey(double value) noexcept
        {
            std::int64_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            return bits >= 0 ? bits
                             : std::numeric_limits<std::int64_t>::min() - bits;
        }

        [[nodiscard]] double
        FromOrderKey(std::int64_t key) noexcept
        {
            const std::int64_t bits
                = key >= 0 ? key
                           : std::numeric_limits<std::int64_t>::min() - key;
            double value = 0.0;
            std::memcpy(&value, &bits, sizeof(value));
            return value;
        }

        /// A sorted side in which each value occurs `weights[i]` times, as a
        /// resample does.
        struct WeightedSide final
        {
            const std::vector<double> *values = nullptr;
            const std::vector<std::uint64_t> *weights = nullptr;
        };

        /// The number of pairs whose difference candidate - baseline is at
        /// most `bound`, in linear time.
        [[nodiscard]] std::uint64_t
        CountDifferences(const WeightedSide &baseline,
                         const WeightedSide &candidate,
                         double bound) noexcept
        {
            const auto &x = *baseline.values;
            const auto &y = *candidate.values;
            std::uint64_t pairs = 0;
            std::uint64_t reached = 0;
            std::size_t next = 0;
            for (std::size_t index = 0; index < x.size(); ++index)
            {
                while (next < y.size() && y[next] - x[index] <= bound)
                {
                    reached += (*candidate.weights)[next];
                    ++next;
                }
                pairs += (*baseline.weights)[index] * reached;
            }
            return pairs;
        }

        /// The smallest difference above `bound`, which has to exist.
        [[nodiscard]] double
        NextDifference(const WeightedSide &baseline,
                       const WeightedSide &candidate,
                       double bound) noexcept
        {
            const auto &x = *baseline.values;
            const auto &y = *candidate.values;
            double smallest = std::numeric_limits<double>::infinity();
            std::size_t next = 0;
            for (std::size_t index = 0; index < x.size(); ++index)
            {
                if ((*baseline.weights)[index] == 0U)
                {
                    continue;
                }
                while (next < y.size()
                       && (y[next] - x[index] <= bound
                           || (*candidate.weights)[next] == 0U))
                {
                    ++next;
                }
                if (next < y.size())
                {
                    smallest = std::min(smallest, y[next] - x[index]);
                }
            }
            return smallest;
        }

        /// The median of all differences candidate - baseline without ever
        /// holding them: a bisection over the doubles for the middle one.
        [[nodiscard]] double
        MedianDifference(const WeightedSide &baseline,
                         const WeightedSide &candidate,
                         std::uint64_t pairs) noexcept
        {
            const std::uint64_t rank = pairs / 2U + pairs % 2U;
            std::int64_t low
                = OrderKey(candidate.values->front() - baseline.values->back());
            std::int64_t high
                = OrderKey(candidate.values->back() - baseline.values->front());
            while (low < high)
            {
                const std::int64_t middle
                    = low
                      + static_cast<std::int64_t>(
                          (static_cast<std::uint64_t>(high)
                           - static_cast<std::uint64_t>(low))
                          / 2U);
                if (CountDifferences(baseline, candidate, FromOrderKey(middle))
                    >= rank)
                {
                    high = middle;
                }
                else
                {
                    low = middle + 1;
                }
            }
            const double first = FromOrderKey(low);
            if (pairs % 2U != 0U
                || CountDifferences(baseline, candidate, first) > rank)
            {
                return first;
            }
            const double second = NextDifference(baseline, candidate, first);
            // Scaled differences are below 2, so the sum cannot overflow, and
            // swapping the sides gives exactly the negated result.
            return 0.5 * (first + second);
        }

        /// The median of a sorted side with weights that add up to `total`.
        [[nodiscard]] double
        WeightedMedian(const WeightedSide &side, std::uint64_t total) noexcept
        {
            const auto at = [&side](std::uint64_t position) {
                std::uint64_t seen = 0;
                std::size_t index = 0;
                while (index + 1U < side.values->size()
                       && seen + (*side.weights)[index] <= position)
                {
                    seen += (*side.weights)[index];
                    ++index;
                }
                return (*side.values)[index];
            };
            const double upper = at(total / 2U);
            const double lower = total % 2U != 0U ? upper : at(total / 2U - 1U);
            return lower + 0.5 * (upper - lower);
        }

        /// Fill `weights` with how often each sample is drawn when as many as
        /// there are get drawn with replacement.
        void
        DrawWeights(BenchmarkRandom &random,
                    std::vector<std::uint64_t> &weights) noexcept
        {
            std::fill(weights.begin(), weights.end(), 0U);
            for (std::size_t draw = 0; draw < weights.size(); ++draw)
            {
                ++weights[static_cast<std::size_t>(
                    random.Below(weights.size()))];
            }
        }

        /// The interval of `estimates` that leaves `tail` on each side.
        [[nodiscard]] std::pair<double, double>
        PercentileInterval(std::vector<double> &estimates, double tail)
        {
            std::sort(estimates.begin(), estimates.end());
            return { Detail::SortedQuantile(estimates, tail),
                     Detail::SortedQuantile(estimates, 1.0 - tail) };
        }

        [[nodiscard]] bool
        IsValid(const BootstrapOptions &options) noexcept
        {
            return options.confidence > 0.0 && options.confidence < 1.0
                   && options.resamples >= 100U;
        }

        [[nodiscard]] ComparisonVerdict
        Judge(const SampleComparison &comparison,
              const ComparisonOptions &options) noexcept
        {
            const double lower = comparison.shift.relativeLower;
            const double upper = comparison.shift.relativeUpper;
            const double effect = options.smallestEffect;
            // Comparisons with NaN are false, which leaves it undecided.
            const bool different = comparison.mannWhitney.pValue
                                   < 1.0 - options.bootstrap.confidence;
            if (different && lower > effect)
            {
                return ComparisonVerdict::kSlower;
            }
            if (different && upper < -effect)
            {
                return ComparisonVerdict::kFaster;
            }
            if (lower >= -effect && upper <= effect)
            {
                return ComparisonVerdict::kEquivalent;
            }
            return ComparisonVerdict::kUndecided;
        }
    } // namespace

    std::string_view
    EffectSizeName(EffectSize size) noexcept
    {
        switch (size)
        {
            case EffectSize::kNegligible:
                return "negligible";
            case EffectSize::kSmall:
                return "small";
            case EffectSize::kMedium:
                return "medium";
            case EffectSize::kLarge:
                return "large";
        }
        return "unknown";
    }

    EffectSize
    ClassifyEffectSize(double delta) noexcept
    {
        const double magnitude = std::fabs(delta);
        if (magnitude < 0.147)
        {
            return EffectSize::kNegligible;
        }
        if (magnitude < 0.33)
        {
            return EffectSize::kSmall;
        }
        if (magnitude < 0.474)
        {
            return EffectSize::kMedium;
        }
        return EffectSize::kLarge;
    }

    std::string_view
    ComparisonVerdictName(ComparisonVerdict verdict) noexcept
    {
        switch (verdict)
        {
            case ComparisonVerdict::kFaster:
                return "faster";
            case ComparisonVerdict::kSlower:
                return "slower";
            case ComparisonVerdict::kEquivalent:
                return "equivalent";
            case ComparisonVerdict::kUndecided:
                return "undecided";
        }
        return "unknown";
    }

    MannWhitneyResult
    MannWhitneyTest(const std::vector<double> &baseline,
                    const std::vector<double> &candidate)
    {
        MannWhitneyResult result;
        if (!Detail::AllFinite(baseline) || !Detail::AllFinite(candidate))
        {
            result.status = StatisticStatus::kNonFiniteInput;
            return result;
        }
        if (baseline.empty() || candidate.empty())
        {
            return result;
        }
        std::vector<double> x = baseline;
        std::vector<double> y = candidate;
        std::sort(x.begin(), x.end());
        std::sort(y.begin(), y.end());

        const PairCounts counts = CountPairs(x, y);
        const std::uint64_t pairs = static_cast<std::uint64_t>(x.size())
                                    * static_cast<std::uint64_t>(y.size());
        const std::uint64_t ties = pairs - counts.greater - counts.smaller;
        result.u = static_cast<double>(counts.greater)
                   + 0.5 * static_cast<double>(ties);
        result.status = StatisticStatus::kOk;

        const double tieTerm = TieTerm(x, y);
        const auto total = static_cast<double>(x.size() + y.size());
        if (Detail::SameValue(std::min(x.front(), y.front()),
                              std::max(x.back(), y.back())))
        {
            result.status = StatisticStatus::kZeroVariance;
            result.z = 0.0;
            result.pValue = 1.0;
            return result;
        }
        if (!(tieTerm > 0.0) && x.size() <= kLargestExactSide
            && y.size() <= kLargestExactSide)
        {
            const std::uint64_t bound
                = std::min(counts.greater, counts.smaller);
            result.exact = true;
            result.pValue = std::min(
                1.0,
                2.0
                    * ExactLowerTail(std::min(x.size(), y.size()),
                                     std::max(x.size(), y.size()),
                                     static_cast<std::size_t>(bound)));
            return result;
        }
        const double mean = 0.5 * static_cast<double>(pairs);
        const double variance
            = static_cast<double>(pairs) / 12.0
              * (total + 1.0 - tieTerm / (total * (total - 1.0)));
        const double distance = result.u - mean;
        // The continuity correction moves U half a pair towards its mean.
        const double corrected = std::max(0.0, std::fabs(distance) - 0.5);
        result.z = std::copysign(corrected / std::sqrt(variance), distance);
        result.pValue = std::erfc(std::fabs(result.z) / std::sqrt(2.0));
        return result;
    }

    WelchResult
    WelchTest(const std::vector<double> &baseline,
              const std::vector<double> &candidate)
    {
        WelchResult result;
        if (!Detail::AllFinite(baseline) || !Detail::AllFinite(candidate))
        {
            result.status = StatisticStatus::kNonFiniteInput;
            return result;
        }
        if (baseline.size() < 2U || candidate.size() < 2U)
        {
            return result;
        }
        const int exponent = std::max(Detail::ScaleExponent(baseline),
                                      Detail::ScaleExponent(candidate));
        const Detail::Moments x
            = Detail::ComputeMoments(Detail::ScaleDown(baseline, exponent));
        const Detail::Moments y
            = Detail::ComputeMoments(Detail::ScaleDown(candidate, exponent));
        const auto n = static_cast<double>(baseline.size());
        const auto m = static_cast<double>(candidate.size());
        const double first = x.variance / n;
        const double second = y.variance / m;
        const double squaredError = first + second;
        if (!(squaredError > 0.0))
        {
            result.status = StatisticStatus::kZeroVariance;
            return result;
        }
        // Shares of the squared error, which do not underflow when squared.
        const double a = first / squaredError;
        const double b = second / squaredError;
        result.status = StatisticStatus::kOk;
        result.t = (y.mean - x.mean) / std::sqrt(squaredError);
        result.degreesOfFreedom = 1.0 / (a * a / (n - 1.0) + b * b / (m - 1.0));
        result.pValue = StudentTwoSided(result.t, result.degreesOfFreedom);
        return result;
    }

    ShiftEstimate
    HodgesLehmannShift(const std::vector<double> &baseline,
                       const std::vector<double> &candidate,
                       const BootstrapOptions &options)
    {
        ShiftEstimate estimate;
        if (!IsValid(options))
        {
            estimate.status = StatisticStatus::kInvalidArgument;
            return estimate;
        }
        if (!Detail::AllFinite(baseline) || !Detail::AllFinite(candidate))
        {
            estimate.status = StatisticStatus::kNonFiniteInput;
            return estimate;
        }
        if (baseline.empty() || candidate.empty())
        {
            return estimate;
        }
        const int exponent = std::max(Detail::ScaleExponent(baseline),
                                      Detail::ScaleExponent(candidate));
        std::vector<double> x = Detail::ScaleDown(baseline, exponent);
        std::vector<double> y = Detail::ScaleDown(candidate, exponent);
        std::sort(x.begin(), x.end());
        std::sort(y.begin(), y.end());
        std::vector<std::uint64_t> xWeights(x.size(), 1U);
        std::vector<std::uint64_t> yWeights(y.size(), 1U);
        const WeightedSide first{ &x, &xWeights };
        const WeightedSide second{ &y, &yWeights };
        const std::uint64_t pairs = static_cast<std::uint64_t>(x.size())
                                    * static_cast<std::uint64_t>(y.size());

        const double shift = MedianDifference(first, second, pairs);
        const double median = Detail::SortedQuantile(x, 0.5);
        estimate.shift = Detail::ScaleUp(shift, exponent);
        if (median > 0.0)
        {
            estimate.relativeShift = shift / median;
        }
        if (x.size() < 2U || y.size() < 2U)
        {
            return estimate;
        }
        if (Detail::SameValue(x.front(), x.back())
            && Detail::SameValue(y.front(), y.back()))
        {
            estimate.status = StatisticStatus::kZeroVariance;
            estimate.lower = estimate.shift;
            estimate.upper = estimate.shift;
            estimate.relativeLower = estimate.relativeShift;
            estimate.relativeUpper = estimate.relativeShift;
            return estimate;
        }

        BenchmarkRandom random(options.seed);
        std::vector<double> shifts;
        std::vector<double> ratios;
        shifts.reserve(options.resamples);
        ratios.reserve(options.resamples);
        bool ratiosDefined = true;
        for (std::size_t round = 0; round < options.resamples; ++round)
        {
            DrawWeights(random, xWeights);
            DrawWeights(random, yWeights);
            const double replicate = MedianDifference(first, second, pairs);
            shifts.push_back(replicate);
            const double resampled = WeightedMedian(first, x.size());
            if (resampled > 0.0)
            {
                ratios.push_back(replicate / resampled);
            }
            else
            {
                ratiosDefined = false;
            }
        }
        const double tail = 0.5 * (1.0 - options.confidence);
        const auto bounds = PercentileInterval(shifts, tail);
        estimate.status = StatisticStatus::kOk;
        estimate.lower = Detail::ScaleUp(bounds.first, exponent);
        estimate.upper = Detail::ScaleUp(bounds.second, exponent);
        if (ratiosDefined && median > 0.0)
        {
            const auto relative = PercentileInterval(ratios, tail);
            estimate.relativeLower = relative.first;
            estimate.relativeUpper = relative.second;
        }
        return estimate;
    }

    CliffsDeltaResult
    CliffsDelta(const std::vector<double> &baseline,
                const std::vector<double> &candidate)
    {
        CliffsDeltaResult result;
        if (!Detail::AllFinite(baseline) || !Detail::AllFinite(candidate))
        {
            result.status = StatisticStatus::kNonFiniteInput;
            return result;
        }
        if (baseline.empty() || candidate.empty())
        {
            return result;
        }
        std::vector<double> x = baseline;
        std::vector<double> y = candidate;
        std::sort(x.begin(), x.end());
        std::sort(y.begin(), y.end());
        const PairCounts counts = CountPairs(x, y);
        const auto pairs
            = static_cast<double>(x.size()) * static_cast<double>(y.size());
        result.status = StatisticStatus::kOk;
        result.delta = (static_cast<double>(counts.greater)
                        - static_cast<double>(counts.smaller))
                       / pairs;
        result.size = ClassifyEffectSize(result.delta);
        return result;
    }

    SampleComparison
    CompareSamples(const std::vector<double> &baseline,
                   const std::vector<double> &candidate,
                   const ComparisonOptions &options)
    {
        SampleComparison comparison;
        if (!IsValid(options.bootstrap)
            || !(options.smallestEffect >= 0.0
                 && std::isfinite(options.smallestEffect)))
        {
            comparison.status = StatisticStatus::kInvalidArgument;
            return comparison;
        }
        comparison.mannWhitney = MannWhitneyTest(baseline, candidate);
        comparison.welch = WelchTest(baseline, candidate);
        comparison.shift
            = HodgesLehmannShift(baseline, candidate, options.bootstrap);
        comparison.cliffsDelta = CliffsDelta(baseline, candidate);
        if (!Detail::AllFinite(baseline) || !Detail::AllFinite(candidate))
        {
            comparison.status = StatisticStatus::kNonFiniteInput;
            return comparison;
        }
        if (baseline.size() < options.minimumSamples
            || candidate.size() < options.minimumSamples || baseline.empty()
            || candidate.empty())
        {
            return comparison;
        }
        comparison.status = StatisticStatus::kOk;
        comparison.verdict = Judge(comparison, options);
        return comparison;
    }
} // namespace Canonique::Catch3
