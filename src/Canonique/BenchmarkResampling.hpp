// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// What the intervals of medians and shifts are resampled with, for one set of
// samples a side and for samples of several processes. Not part of the
// interface.

#include <Canonique/Catch3/Benchmark/Stats.hpp>
#include <cstdint>
#include <utility>
#include <vector>

namespace Canonique::Catch3::Detail
{
    /// A sorted side in which each value occurs `weights[i]` times, as a
    /// resample does.
    struct WeightedSide final
    {
        const std::vector<double> *values = nullptr;
        const std::vector<std::uint64_t> *weights = nullptr;
    };

    /// The median of all differences candidate - baseline over `pairs` pairs,
    /// without ever holding them.
    [[nodiscard]] double
    MedianDifference(const WeightedSide &baseline,
                     const WeightedSide &candidate,
                     std::uint64_t pairs) noexcept;

    /// The median of a sorted side with weights that add up to `total`.
    [[nodiscard]] double
    WeightedMedian(const WeightedSide &side, std::uint64_t total) noexcept;

    /// The interval of `estimates` that leaves `tail` on each side.
    [[nodiscard]] std::pair<double, double>
    PercentileInterval(std::vector<double> &estimates, double tail);

    [[nodiscard]] bool
    IsValid(const BootstrapOptions &options) noexcept;

    /// The verdict of a comparison whose numbers are filled in.
    [[nodiscard]] ComparisonVerdict
    Judge(const SampleComparison &comparison,
          const ComparisonOptions &options) noexcept;

    /// The samples of one side, one set for each process that measured.
    using SampleGroups = std::vector<std::vector<double>>;

    /// Every sample, set after set.
    [[nodiscard]] std::vector<double>
    Flatten(const SampleGroups &groups);

    /// An interval of the median that counts how the processes differ: a
    /// resample draws processes with replacement, then samples within each
    /// (percentile bootstrap). With one process it is BootstrapInterval.
    [[nodiscard]] ConfidenceInterval
    GroupedMedianInterval(const SampleGroups &groups,
                          const BootstrapOptions &options);

    /// CompareSamples of all the samples, but with the interval of the shift
    /// resampled by process, as GroupedMedianInterval does. With at most one
    /// process a side it is CompareSamples.
    [[nodiscard]] SampleComparison
    CompareGroupedSamples(const SampleGroups &baseline,
                          const SampleGroups &candidate,
                          const ComparisonOptions &options);
} // namespace Canonique::Catch3::Detail
