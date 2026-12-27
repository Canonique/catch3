// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark/Stats.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "BenchmarkMath.hpp"

namespace Canonique::Catch3
{
    namespace
    {
        constexpr std::size_t kMinimumDiagnosisSamples = 20;
        /// Grid points of the density per bandwidth, and at most in all.
        constexpr double kPointsPerBandwidth = 8.0;
        constexpr std::size_t kLargestGrid = 4096;
        /// Two peaks are one mode unless the density between them falls to
        /// this share of the lower one.
        constexpr double kLargestValley = 0.5;
        /// A mode holds at least one sample in this many, and at least the
        /// number after it: two or three stragglers of a small set are not one.
        constexpr std::size_t kSamplesPerModeSample = 10;
        constexpr std::size_t kSmallestModeSamples = 4;

        /// A Gaussian kernel density estimate on an even grid.
        struct Density final
        {
            double origin = 0.0;
            double step = 0.0;
            std::vector<double> values;

            [[nodiscard]] double
            At(std::size_t index) const noexcept
            {
                return origin + static_cast<double>(index) * step;
            }
        };

        /// Silverman's rule of thumb, never finer than the granularity of the
        /// samples. Its standard deviation leaves out the samples beyond
        /// Tukey's outer fences: one of them would otherwise widen the kernel
        /// until neighbouring modes run together.
        [[nodiscard]] double
        Bandwidth(const std::vector<double> &sorted, double granularity)
        {
            const double lower = Detail::SortedQuantile(sorted, 0.25);
            const double upper = Detail::SortedQuantile(sorted, 0.75);
            const double range = upper - lower;
            auto first = sorted.begin();
            auto last = sorted.end();
            if (range > 0.0)
            {
                first = std::lower_bound(sorted.begin(),
                                         sorted.end(),
                                         lower - 3.0 * range);
                last = std::upper_bound(sorted.begin(),
                                        sorted.end(),
                                        upper + 3.0 * range);
            }
            const double deviation
                = std::sqrt(Detail::ComputeMoments({ first, last }).variance);
            double spread = deviation;
            if (range > 0.0)
            {
                spread = deviation > 0.0 ? std::min(deviation, range / 1.34)
                                         : range / 1.34;
            }
            return std::max(
                0.9 * spread
                    * std::pow(static_cast<double>(sorted.size()), -0.2),
                granularity);
        }

        /// The density between `low` and `high`, which lies above it. Samples
        /// are binned first, which keeps the time linear.
        [[nodiscard]] Density
        EstimateDensity(const std::vector<double> &sorted,
                        double bandwidth,
                        double low,
                        double high)
        {
            const double wanted
                = std::ceil((high - low) * kPointsPerBandwidth / bandwidth)
                  + 1.0;
            const std::size_t points
                = wanted < static_cast<double>(kLargestGrid)
                      ? static_cast<std::size_t>(wanted)
                      : kLargestGrid;
            Density density;
            density.origin = low;
            density.step = (high - low) / static_cast<double>(points - 1U);

            std::vector<double> bins(points, 0.0);
            for (const double value : sorted)
            {
                if (!(value >= low && value <= high))
                {
                    continue;
                }
                // Rounding can put a sample at `high` past the last point.
                const double position
                    = std::min((value - low) / density.step,
                               static_cast<double>(points - 1U));
                const auto below = static_cast<std::size_t>(position);
                const double weight = position - static_cast<double>(below);
                bins[below] += 1.0 - weight;
                if (below + 1U < points)
                {
                    bins[below + 1U] += weight;
                }
            }

            const auto reach = static_cast<std::size_t>(
                std::min(std::ceil(4.0 * bandwidth / density.step),
                         static_cast<double>(points - 1U)));
            std::vector<double> kernel(reach + 1U);
            for (std::size_t offset = 0; offset <= reach; ++offset)
            {
                const double z
                    = static_cast<double>(offset) * density.step / bandwidth;
                kernel[offset] = std::exp(-0.5 * z * z);
            }
            density.values.assign(points, 0.0);
            for (std::size_t bin = 0; bin < points; ++bin)
            {
                if (!(bins[bin] > 0.0))
                {
                    continue;
                }
                const std::size_t first = bin > reach ? bin - reach : 0U;
                const std::size_t last = std::min(bin + reach, points - 1U);
                for (std::size_t at = first; at <= last; ++at)
                {
                    density.values[at]
                        += bins[bin] * kernel[at > bin ? at - bin : bin - at];
                }
            }
            return density;
        }

        /// The middle of every run of equal values that is higher than both
        /// of its neighbours.
        [[nodiscard]] std::vector<std::size_t>
        FindPeaks(const std::vector<double> &values)
        {
            std::vector<std::size_t> peaks;
            std::size_t first = 0;
            while (first < values.size())
            {
                std::size_t last = first;
                while (last + 1U < values.size()
                       && Detail::SameValue(values[last + 1U], values[first]))
                {
                    ++last;
                }
                const bool rises
                    = first == 0U || values[first - 1U] < values[first];
                const bool falls = last + 1U == values.size()
                                   || values[last + 1U] < values[first];
                if (rises && falls && values[first] > 0.0)
                {
                    peaks.push_back(first + (last - first) / 2U);
                }
                first = last + 1U;
            }
            return peaks;
        }

        /// The lowest grid point between two peaks.
        [[nodiscard]] std::size_t
        Valley(const std::vector<double> &values,
               std::size_t left,
               std::size_t right)
        {
            const auto begin = values.begin();
            return static_cast<std::size_t>(
                std::min_element(begin + static_cast<std::ptrdiff_t>(left),
                                 begin + static_cast<std::ptrdiff_t>(right))
                - begin);
        }

        /// How little the density falls between two peaks: the valley over
        /// the lower peak.
        [[nodiscard]] double
        Connection(const std::vector<double> &values,
                   std::size_t left,
                   std::size_t right)
        {
            return values[Valley(values, left, right)]
                   / std::min(values[left], values[right]);
        }

        /// Drop the lower of two neighbouring peaks while some pair has no
        /// clear valley between them.
        void
        MergeConnectedPeaks(const std::vector<double> &values,
                            std::vector<std::size_t> &peaks)
        {
            while (peaks.size() > 1U)
            {
                double highest = kLargestValley;
                std::size_t found = peaks.size();
                for (std::size_t left = 0; left + 1U < peaks.size(); ++left)
                {
                    const double connection
                        = Connection(values, peaks[left], peaks[left + 1U]);
                    if (connection > highest)
                    {
                        highest = connection;
                        found = left;
                    }
                }
                if (found == peaks.size())
                {
                    return;
                }
                const std::size_t lower
                    = values[peaks[found]] < values[peaks[found + 1U]]
                          ? found
                          : found + 1U;
                peaks.erase(peaks.begin() + static_cast<std::ptrdiff_t>(lower));
            }
        }

        /// The position in `peaks` of the peak with the fewest samples
        /// between its valleys, and how many those are.
        struct SmallestMode final
        {
            std::size_t peak = 0;
            std::size_t samples = 0;
        };

        [[nodiscard]] SmallestMode
        FindSmallestMode(const Density &density,
                         const std::vector<std::size_t> &peaks,
                         const std::vector<double> &sorted)
        {
            SmallestMode smallest{ 0, sorted.size() + 1U };
            std::size_t counted = 0;
            for (std::size_t peak = 0; peak < peaks.size(); ++peak)
            {
                std::size_t end = sorted.size();
                if (peak + 1U < peaks.size())
                {
                    const double boundary = density.At(
                        Valley(density.values, peaks[peak], peaks[peak + 1U]));
                    end = static_cast<std::size_t>(
                        std::upper_bound(sorted.begin(), sorted.end(), boundary)
                        - sorted.begin());
                }
                if (end - counted < smallest.samples)
                {
                    smallest = { peak, end - counted };
                }
                counted = end;
            }
            return smallest;
        }

        /// The modes of sorted samples that are not all equal.
        [[nodiscard]] std::vector<double>
        FindLinearModes(const std::vector<double> &sorted, double granularity)
        {
            const double bandwidth = Bandwidth(sorted, granularity);
            if (!(bandwidth > 0.0 && std::isfinite(bandwidth)))
            {
                return { Detail::SortedQuantile(sorted, 0.5) };
            }
            const std::size_t needed
                = std::max((sorted.size() + kSamplesPerModeSample - 1U)
                               / kSamplesPerModeSample,
                           kSmallestModeSamples);
            // Fewer samples than a mode needs cannot make one, so that many of
            // the farthest on each side do not set the range of the grid: one
            // preempted sample would otherwise coarsen it for all the others.
            const double low = sorted[needed - 1U] - 3.0 * bandwidth;
            const double high
                = sorted[sorted.size() - needed] + 3.0 * bandwidth;
            // Nearly all samples equal, the rest closer than rounding shows.
            if (!((high - low) / static_cast<double>(kLargestGrid) > 0.0))
            {
                return { Detail::SortedQuantile(sorted, 0.5) };
            }
            const Density density
                = EstimateDensity(sorted, bandwidth, low, high);
            std::vector<std::size_t> peaks = FindPeaks(density.values);
            MergeConnectedPeaks(density.values, peaks);
            while (peaks.size() > 1U)
            {
                const SmallestMode smallest
                    = FindSmallestMode(density, peaks, sorted);
                if (smallest.samples >= needed)
                {
                    break;
                }
                peaks.erase(peaks.begin()
                            + static_cast<std::ptrdiff_t>(smallest.peak));
            }
            std::vector<double> modes;
            modes.reserve(peaks.size());
            for (const std::size_t peak : peaks)
            {
                modes.push_back(density.At(peak));
            }
            return modes;
        }

        /// Positive samples are looked at on a logarithmic scale. Timing
        /// noise is mostly a factor, and on a linear scale the long right tail
        /// of an ordinary distribution falls apart into small peaks.
        [[nodiscard]] std::vector<double>
        FindModes(const std::vector<double> &sorted, double granularity)
        {
            if (!(sorted.front() > 0.0))
            {
                return FindLinearModes(sorted, granularity);
            }
            std::vector<double> logarithms;
            logarithms.reserve(sorted.size());
            for (const double value : sorted)
            {
                logarithms.push_back(std::log(value));
            }
            std::vector<double> modes = FindLinearModes(
                logarithms,
                granularity / Detail::SortedQuantile(sorted, 0.5));
            for (double &mode : modes)
            {
                mode = std::exp(mode);
            }
            return modes;
        }

        /// Sort [first, last) of `values` and count the pairs that were out of
        /// order.
        [[nodiscard]] std::uint64_t
        CountInversions(std::vector<double> &values,
                        std::vector<double> &buffer,
                        std::size_t first,
                        std::size_t last)
        {
            if (last - first < 2U)
            {
                return 0;
            }
            const std::size_t middle = first + (last - first) / 2U;
            std::uint64_t inversions
                = CountInversions(values, buffer, first, middle)
                  + CountInversions(values, buffer, middle, last);
            std::size_t left = first;
            std::size_t right = middle;
            for (std::size_t out = first; out < last; ++out)
            {
                if (right >= last
                    || (left < middle && !(values[right] < values[left])))
                {
                    buffer[out] = values[left++];
                }
                else
                {
                    inversions += middle - left;
                    buffer[out] = values[right++];
                }
            }
            std::copy(buffer.begin() + static_cast<std::ptrdiff_t>(first),
                      buffer.begin() + static_cast<std::ptrdiff_t>(last),
                      values.begin() + static_cast<std::ptrdiff_t>(first));
            return inversions;
        }

        /// The Mann-Kendall trend test with the tie correction and the
        /// continuity correction, for samples that are not all equal.
        [[nodiscard]] double
        TrendScore(const std::vector<double> &inOrder)
        {
            std::vector<double> sorted = inOrder;
            std::vector<double> buffer(sorted.size());
            const std::uint64_t inversions
                = CountInversions(sorted, buffer, 0, sorted.size());

            const auto count = static_cast<double>(sorted.size());
            double variance = count * (count - 1.0) * (2.0 * count + 5.0);
            std::uint64_t tied = 0;
            std::size_t start = 0;
            for (std::size_t index = 1; index <= sorted.size(); ++index)
            {
                if (index == sorted.size()
                    || !Detail::SameValue(sorted[index], sorted[start]))
                {
                    const std::uint64_t size = index - start;
                    tied += size * (size - 1U) / 2U;
                    const auto group = static_cast<double>(size);
                    variance -= group * (group - 1.0) * (2.0 * group + 5.0);
                    start = index;
                }
            }
            variance /= 18.0;

            const std::uint64_t pairs
                = static_cast<std::uint64_t>(sorted.size())
                  * (sorted.size() - 1U) / 2U;
            // Rising pairs minus falling pairs.
            const double trend = static_cast<double>(pairs - tied)
                                 - 2.0 * static_cast<double>(inversions);
            const double corrected = std::max(0.0, std::fabs(trend) - 1.0);
            return std::copysign(corrected / std::sqrt(variance), trend);
        }

        [[nodiscard]] double
        MedianOf(std::vector<double> values)
        {
            std::sort(values.begin(), values.end());
            return Detail::SortedQuantile(values, 0.5);
        }
    } // namespace

    SampleDiagnosis
    DiagnoseSamples(const std::vector<double> &samplesInOrder,
                    const DiagnosisOptions &options)
    {
        SampleDiagnosis diagnosis;
        if (!(options.granularity >= 0.0 && std::isfinite(options.granularity))
            || !(options.driftSignificance >= 0.0
                 && options.driftSignificance <= 1.0)
            || !(options.driftSmallestChange >= 0.0))
        {
            diagnosis.status = StatisticStatus::kInvalidArgument;
            return diagnosis;
        }
        if (!Detail::AllFinite(samplesInOrder))
        {
            diagnosis.status = StatisticStatus::kNonFiniteInput;
            return diagnosis;
        }
        if (samplesInOrder.size() < kMinimumDiagnosisSamples)
        {
            return diagnosis;
        }
        const int exponent = Detail::ScaleExponent(samplesInOrder);
        const std::vector<double> values
            = Detail::ScaleDown(samplesInOrder, exponent);
        std::vector<double> sorted = values;
        std::sort(sorted.begin(), sorted.end());

        if (Detail::SameValue(sorted.front(), sorted.back()))
        {
            diagnosis.status = StatisticStatus::kZeroVariance;
            diagnosis.modes = { Detail::ScaleUp(sorted.front(), exponent) };
            diagnosis.driftScore = 0.0;
            diagnosis.driftPValue = 1.0;
            diagnosis.driftRelativeChange = 0.0;
            return diagnosis;
        }
        diagnosis.status = StatisticStatus::kOk;
        diagnosis.modes
            = FindModes(sorted, std::ldexp(options.granularity, -exponent));
        for (double &mode : diagnosis.modes)
        {
            mode = Detail::ScaleUp(mode, exponent);
        }
        diagnosis.multimodal = diagnosis.modes.size() > 1U;

        diagnosis.driftScore = TrendScore(values);
        diagnosis.driftPValue
            = std::erfc(std::fabs(diagnosis.driftScore) / std::sqrt(2.0));
        const auto third = static_cast<std::ptrdiff_t>(values.size() / 3U);
        const double first
            = MedianOf({ values.begin(), values.begin() + third });
        const double last = MedianOf({ values.end() - third, values.end() });
        const double median = Detail::SortedQuantile(sorted, 0.5);
        if (median > 0.0)
        {
            diagnosis.driftRelativeChange = (last - first) / median;
        }
        diagnosis.drifting = diagnosis.driftPValue < options.driftSignificance
                             && std::fabs(diagnosis.driftRelativeChange)
                                    >= options.driftSmallestChange;
        return diagnosis;
    }
} // namespace Canonique::Catch3
