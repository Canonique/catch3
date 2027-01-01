// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// Samples of several processes. The samples of one process share its address
// layout and heap, so they say less than as many samples of several processes.
// The intervals here resample processes first and so stay wide when the
// processes disagree; pooled samples alone would hide it.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "BenchmarkMath.hpp"
#include "BenchmarkResampling.hpp"

namespace Canonique::Catch3::Detail
{
    namespace
    {
        /// One side: its samples sorted, and where those of each process
        /// went.
        struct GroupedSide final
        {
            std::vector<double> sorted;
            std::vector<std::vector<std::size_t>> slots;
            std::vector<std::uint64_t> weights;
        };

        [[nodiscard]] GroupedSide
        Sorted(const SampleGroups &groups, int exponent)
        {
            std::vector<std::pair<double, std::size_t>> tagged;
            std::size_t kept = 0;
            for (const auto &group : groups)
            {
                if (group.empty())
                {
                    continue;
                }
                for (const double value : ScaleDown(group, exponent))
                {
                    tagged.emplace_back(value, kept);
                }
                ++kept;
            }
            std::sort(tagged.begin(), tagged.end());
            GroupedSide side;
            side.slots.resize(kept);
            side.sorted.reserve(tagged.size());
            for (const auto &[value, group] : tagged)
            {
                side.slots[group].push_back(side.sorted.size());
                side.sorted.push_back(value);
            }
            side.weights.assign(side.sorted.size(), 1U);
            return side;
        }

        /// Draw as many processes as there are, and from each as many samples
        /// as it has. Returns the number of samples drawn.
        std::uint64_t
        Draw(BenchmarkRandom &random, GroupedSide &side) noexcept
        {
            std::fill(side.weights.begin(), side.weights.end(), 0U);
            std::uint64_t total = 0;
            for (std::size_t draw = 0; draw < side.slots.size(); ++draw)
            {
                const auto &slot = side.slots[static_cast<std::size_t>(
                    random.Below(side.slots.size()))];
                for (std::size_t sample = 0; sample < slot.size(); ++sample)
                {
                    ++side.weights[slot[static_cast<std::size_t>(
                        random.Below(slot.size()))]];
                }
                total += slot.size();
            }
            return total;
        }

        [[nodiscard]] std::size_t
        Processes(const SampleGroups &groups) noexcept
        {
            return static_cast<std::size_t>(
                std::count_if(groups.begin(),
                              groups.end(),
                              [](const std::vector<double> &group) {
                                  return !group.empty();
                              }));
        }

        [[nodiscard]] ShiftEstimate
        GroupedShift(const SampleGroups &baseline,
                     const SampleGroups &candidate,
                     const std::vector<double> &allBaseline,
                     const std::vector<double> &allCandidate,
                     const BootstrapOptions &options)
        {
            ShiftEstimate estimate;
            const int exponent = std::max(ScaleExponent(allBaseline),
                                          ScaleExponent(allCandidate));
            GroupedSide x = Sorted(baseline, exponent);
            GroupedSide y = Sorted(candidate, exponent);
            const WeightedSide first{ &x.sorted, &x.weights };
            const WeightedSide second{ &y.sorted, &y.weights };
            const std::uint64_t pairs
                = static_cast<std::uint64_t>(x.sorted.size())
                  * static_cast<std::uint64_t>(y.sorted.size());
            const double shift = MedianDifference(first, second, pairs);
            const double median = SortedQuantile(x.sorted, 0.5);
            estimate.shift = ScaleUp(shift, exponent);
            if (median > 0.0)
            {
                estimate.relativeShift = shift / median;
            }
            if (x.sorted.size() < 2U || y.sorted.size() < 2U)
            {
                return estimate;
            }
            if (SameValue(x.sorted.front(), x.sorted.back())
                && SameValue(y.sorted.front(), y.sorted.back()))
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
                const std::uint64_t drawnBaseline = Draw(random, x);
                const std::uint64_t drawnCandidate = Draw(random, y);
                const double replicate
                    = MedianDifference(first,
                                       second,
                                       drawnBaseline * drawnCandidate);
                shifts.push_back(replicate);
                const double resampled = WeightedMedian(first, drawnBaseline);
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
            estimate.lower = ScaleUp(bounds.first, exponent);
            estimate.upper = ScaleUp(bounds.second, exponent);
            if (ratiosDefined && median > 0.0)
            {
                const auto relative = PercentileInterval(ratios, tail);
                estimate.relativeLower = relative.first;
                estimate.relativeUpper = relative.second;
            }
            return estimate;
        }
    } // namespace

    std::vector<double>
    Flatten(const SampleGroups &groups)
    {
        std::vector<double> all;
        for (const auto &group : groups)
        {
            all.insert(all.end(), group.begin(), group.end());
        }
        return all;
    }

    ConfidenceInterval
    GroupedMedianInterval(const SampleGroups &groups,
                          const BootstrapOptions &options)
    {
        const std::vector<double> all = Flatten(groups);
        if (Processes(groups) <= 1U)
        {
            return BootstrapInterval(all, BootstrapStatistic::kMedian, options);
        }
        ConfidenceInterval interval;
        if (!IsValid(options))
        {
            interval.status = StatisticStatus::kInvalidArgument;
            return interval;
        }
        if (!AllFinite(all))
        {
            interval.status = StatisticStatus::kNonFiniteInput;
            return interval;
        }
        const int exponent = ScaleExponent(all);
        GroupedSide side = Sorted(groups, exponent);
        const double median = SortedQuantile(side.sorted, 0.5);
        interval.estimate = ScaleUp(median, exponent);
        if (SameValue(side.sorted.front(), side.sorted.back()))
        {
            interval.status = StatisticStatus::kZeroVariance;
            interval.lower = interval.estimate;
            interval.upper = interval.estimate;
            return interval;
        }
        BenchmarkRandom random(options.seed);
        std::vector<double> medians;
        medians.reserve(options.resamples);
        const WeightedSide weighted{ &side.sorted, &side.weights };
        for (std::size_t round = 0; round < options.resamples; ++round)
        {
            const std::uint64_t drawn = Draw(random, side);
            medians.push_back(WeightedMedian(weighted, drawn));
        }
        const auto bounds
            = PercentileInterval(medians, 0.5 * (1.0 - options.confidence));
        interval.status = StatisticStatus::kOk;
        interval.lower = ScaleUp(bounds.first, exponent);
        interval.upper = ScaleUp(bounds.second, exponent);
        return interval;
    }

    SampleComparison
    CompareGroupedSamples(const SampleGroups &baseline,
                          const SampleGroups &candidate,
                          const ComparisonOptions &options)
    {
        const std::vector<double> x = Flatten(baseline);
        const std::vector<double> y = Flatten(candidate);
        const bool grouped
            = Processes(baseline) > 1U || Processes(candidate) > 1U;
        if (!grouped || x.empty() || y.empty() || !AllFinite(x) || !AllFinite(y)
            || !IsValid(options.bootstrap))
        {
            return CompareSamples(x, y, options);
        }
        SampleComparison comparison;
        if (!(options.smallestEffect >= 0.0))
        {
            comparison.status = StatisticStatus::kInvalidArgument;
            return comparison;
        }
        comparison.mannWhitney = MannWhitneyTest(x, y);
        comparison.welch = WelchTest(x, y);
        comparison.cliffsDelta = CliffsDelta(x, y);
        comparison.shift
            = GroupedShift(baseline, candidate, x, y, options.bootstrap);
        if (x.size() < options.minimumSamples
            || y.size() < options.minimumSamples)
        {
            return comparison;
        }
        comparison.status = StatisticStatus::kOk;
        comparison.verdict = Judge(comparison, options);
        return comparison;
    }
} // namespace Canonique::Catch3::Detail
