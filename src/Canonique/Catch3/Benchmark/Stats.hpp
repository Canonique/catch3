// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// Statistics over the samples of a benchmark. A sample is one measured time,
/// so smaller is better. No function here needs the samples sorted.
///
/// A result that has a `status` reports there why it says nothing. A number
/// that cannot be computed is NaN.

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <vector>

namespace Canonique::Catch3
{
    /// Whether a statistic says something about its input.
    enum class StatisticStatus : std::uint8_t
    {
        /// The result is meaningful.
        kOk,
        /// There are fewer samples than the statistic needs.
        kTooFewSamples,
        /// A sample is NaN or infinite. No number is computed.
        kNonFiniteInput,
        /// The samples do not vary. Numbers that exist without variation, such
        /// as a location or a difference of locations, are still set.
        kZeroVariance,
        /// An option is outside its range, or two inputs that belong together
        /// differ in length.
        kInvalidArgument,
    };

    /// The status as a lower-case phrase, such as "too few samples".
    [[nodiscard]] std::string_view
    StatisticStatusName(StatisticStatus status) noexcept;

    /// Deterministic random numbers, the same on every platform for the same
    /// seed (SplitMix64). Not for cryptography.
    class BenchmarkRandom final
    {
    public:
        explicit BenchmarkRandom(std::uint64_t seed) noexcept
            : state_(seed)
        {}

        /// The next number of the sequence, uniform over 64 bits.
        [[nodiscard]] std::uint64_t
        Next() noexcept;

        /// A number uniform in [0, bound), without modulo bias; 0 when `bound`
        /// is 0.
        [[nodiscard]] std::uint64_t
        Below(std::uint64_t bound) noexcept;

    private:
        std::uint64_t state_;
    };

    /// Location, spread and tail of one set of samples. Percentiles follow one
    /// rule, linear interpolation between the order statistics (type 7 of
    /// Hyndman and Fan, the default of R and NumPy): percentile p of the
    /// sorted x[0] to x[n-1] lies at position (n - 1) * p / 100.
    ///
    /// A percentile beyond 100 * (1 - 1/n) lies between the two largest
    /// samples and says nothing about the tail: p99.9 needs about 1000.
    struct SampleSummary final
    {
        StatisticStatus status = StatisticStatus::kTooFewSamples;
        std::size_t count = 0;
        double minimum = std::numeric_limits<double>::quiet_NaN();
        double maximum = std::numeric_limits<double>::quiet_NaN();
        double mean = std::numeric_limits<double>::quiet_NaN();
        /// With n - 1 in the denominator; NaN for a single sample.
        double standardDeviation = std::numeric_limits<double>::quiet_NaN();
        double median = std::numeric_limits<double>::quiet_NaN();
        double lowerQuartile = std::numeric_limits<double>::quiet_NaN();
        double upperQuartile = std::numeric_limits<double>::quiet_NaN();
        double percentile90 = std::numeric_limits<double>::quiet_NaN();
        double percentile95 = std::numeric_limits<double>::quiet_NaN();
        double percentile99 = std::numeric_limits<double>::quiet_NaN();
        double percentile999 = std::numeric_limits<double>::quiet_NaN();
        /// The median of the distances to the median, not scaled.
        double medianAbsoluteDeviation
            = std::numeric_limits<double>::quiet_NaN();
        double interquartileRange = std::numeric_limits<double>::quiet_NaN();
    };

    /// Summarize the samples. The status is kOk from one sample on, also when
    /// all samples are equal; no sample gives kTooFewSamples.
    [[nodiscard]] SampleSummary
    SummarizeSamples(const std::vector<double> &samples);

    /// The percentile `percent`, from 0 to 100, by the rule of SampleSummary.
    /// NaN for no samples, a sample that is not finite, or `percent` outside
    /// its range.
    [[nodiscard]] double
    Percentile(const std::vector<double> &samples, double percent);

    /// Where a sample lies relative to Tukey's fences, which stand 1.5 (inner)
    /// and 3 (outer) interquartile ranges outside the quartiles.
    enum class OutlierClass : std::uint8_t
    {
        kLowSevere,
        kLowMild,
        kNone,
        kHighMild,
        kHighSevere,
    };

    /// A modified Z score of a larger magnitude marks an outlier.
    inline constexpr double kModifiedZThreshold = 3.5;

    /// Outliers by two rules. Both only mark samples; none is removed.
    struct OutlierReport final
    {
        StatisticStatus status = StatisticStatus::kTooFewSamples;
        double lowerOuterFence = std::numeric_limits<double>::quiet_NaN();
        double lowerInnerFence = std::numeric_limits<double>::quiet_NaN();
        double upperInnerFence = std::numeric_limits<double>::quiet_NaN();
        double upperOuterFence = std::numeric_limits<double>::quiet_NaN();
        std::size_t lowSevere = 0;
        std::size_t lowMild = 0;
        std::size_t highMild = 0;
        std::size_t highSevere = 0;
        /// Samples whose modified Z score exceeds kModifiedZThreshold.
        std::size_t modifiedZOutliers = 0;
        /// The Tukey class of each sample, in the order given.
        std::vector<OutlierClass> tukeyClasses;
        /// The modified Z score of each sample (Iglewicz and Hoaglin), in the
        /// order given: 0.6745 (x - median) / MAD, or, when the MAD is zero,
        /// (x - median) / (1.253314 * mean absolute deviation).
        std::vector<double> modifiedZScores;
    };

    /// Classify every sample. It needs 4 samples; with fewer the status is
    /// kTooFewSamples. Equal samples give kZeroVariance and no outlier. When
    /// only the interquartile range is zero, which a coarse clock produces,
    /// every sample away from the quartiles is a severe outlier by Tukey's
    /// rule.
    [[nodiscard]] OutlierReport
    ClassifyOutliers(const std::vector<double> &samples);

    /// Which number a bootstrap interval is about.
    enum class BootstrapStatistic : std::uint8_t
    {
        kMean,
        kMedian,
    };

    /// How a bootstrap interval is computed. Its time grows with
    /// `resamples` times the number of samples.
    struct BootstrapOptions final
    {
        /// Coverage of the interval, between 0 and 1, both excluded.
        double confidence = 0.95;
        /// Resamples drawn; at least 100.
        std::size_t resamples = 10000;
        /// The same seed and samples give the same interval.
        std::uint64_t seed = 0x43617463683342ULL;
    };

    /// A bias-corrected and accelerated (BCa) bootstrap confidence interval.
    /// It assumes independent samples and is too narrow for drifting ones.
    /// With fewer than about 20 samples it covers less than it claims.
    struct ConfidenceInterval final
    {
        /// kTooFewSamples below 2 samples (the estimate is still set for one);
        /// kZeroVariance for equal samples, with both ends on the estimate.
        StatisticStatus status = StatisticStatus::kTooFewSamples;
        double estimate = std::numeric_limits<double>::quiet_NaN();
        double lower = std::numeric_limits<double>::quiet_NaN();
        double upper = std::numeric_limits<double>::quiet_NaN();
        /// z0, the normal quantile of the share of resamples below the
        /// estimate.
        double biasCorrection = std::numeric_limits<double>::quiet_NaN();
        /// a, from the jackknife.
        double acceleration = std::numeric_limits<double>::quiet_NaN();
    };

    /// Bootstrap the mean or the median of the samples.
    [[nodiscard]] ConfidenceInterval
    BootstrapInterval(const std::vector<double> &samples,
                      BootstrapStatistic statistic,
                      const BootstrapOptions &options = {});

    /// Result of the Mann-Whitney U test, which asks whether one side tends to
    /// give larger samples than the other. It assumes no distribution.
    struct MannWhitneyResult final
    {
        /// kTooFewSamples when a side is empty; kZeroVariance when every
        /// sample of both sides is equal, with a p-value of 1.
        StatisticStatus status = StatisticStatus::kTooFewSamples;
        /// Pairs in which the candidate sample is larger, ties counting half.
        double u = std::numeric_limits<double>::quiet_NaN();
        /// The normal deviate, positive when the candidate is larger; NaN for
        /// an exact p-value.
        double z = std::numeric_limits<double>::quiet_NaN();
        /// Two-sided. With fewer than 4 samples a side it cannot be below
        /// 0.05.
        double pValue = std::numeric_limits<double>::quiet_NaN();
        /// The p-value comes from the exact distribution of U, used for up to
        /// 50 samples a side without ties; otherwise from the normal
        /// approximation with tie and continuity correction.
        bool exact = false;
    };

    [[nodiscard]] MannWhitneyResult
    MannWhitneyTest(const std::vector<double> &baseline,
                    const std::vector<double> &candidate);

    /// Result of Welch's t-test, which compares two means without assuming
    /// equal variances. It does assume roughly normal means, which skewed
    /// timings give only for large samples.
    struct WelchResult final
    {
        /// kTooFewSamples below 2 samples a side. kZeroVariance when neither
        /// side varies: the test then says nothing, and all numbers are NaN.
        StatisticStatus status = StatisticStatus::kTooFewSamples;
        /// Positive when the candidate mean is larger.
        double t = std::numeric_limits<double>::quiet_NaN();
        double degreesOfFreedom = std::numeric_limits<double>::quiet_NaN();
        /// Two-sided.
        double pValue = std::numeric_limits<double>::quiet_NaN();
    };

    [[nodiscard]] WelchResult
    WelchTest(const std::vector<double> &baseline,
              const std::vector<double> &candidate);

    /// The Hodges-Lehmann estimate of the shift between two sides, the median
    /// of all differences candidate - baseline, with a percentile bootstrap
    /// interval. A positive shift means the candidate is slower. Memory grows
    /// with the number of samples, not with the number of pairs.
    struct ShiftEstimate final
    {
        /// kTooFewSamples when a side is empty, or has a single sample, in
        /// which case only the shift is set. kZeroVariance when neither side
        /// varies: both ends of the interval are then the shift.
        StatisticStatus status = StatisticStatus::kTooFewSamples;
        /// In the unit of the samples.
        double shift = std::numeric_limits<double>::quiet_NaN();
        double lower = std::numeric_limits<double>::quiet_NaN();
        double upper = std::numeric_limits<double>::quiet_NaN();
        /// The shift as a fraction of the baseline median, 0.05 for 5%. NaN,
        /// as are its bounds, when that median is not positive.
        double relativeShift = std::numeric_limits<double>::quiet_NaN();
        double relativeLower = std::numeric_limits<double>::quiet_NaN();
        double relativeUpper = std::numeric_limits<double>::quiet_NaN();
    };

    [[nodiscard]] ShiftEstimate
    HodgesLehmannShift(const std::vector<double> &baseline,
                       const std::vector<double> &candidate,
                       const BootstrapOptions &options = {});

    /// The size of an effect by Cliff's delta, with the limits of Romano and
    /// others (2006): negligible below 0.147, small below 0.33, medium below
    /// 0.474, large from there on.
    enum class EffectSize : std::uint8_t
    {
        kNegligible,
        kSmall,
        kMedium,
        kLarge,
    };

    /// "negligible", "small", "medium" or "large".
    [[nodiscard]] std::string_view
    EffectSizeName(EffectSize size) noexcept;

    /// The name of a magnitude of Cliff's delta.
    [[nodiscard]] EffectSize
    ClassifyEffectSize(double delta) noexcept;

    /// Cliff's delta: the share of pairs in which the candidate is larger
    /// minus the share in which it is smaller, from -1 to 1. It says how
    /// consistently one side wins, not by how much.
    struct CliffsDeltaResult final
    {
        /// kTooFewSamples when a side is empty.
        StatisticStatus status = StatisticStatus::kTooFewSamples;
        double delta = std::numeric_limits<double>::quiet_NaN();
        EffectSize size = EffectSize::kNegligible;
    };

    [[nodiscard]] CliffsDeltaResult
    CliffsDelta(const std::vector<double> &baseline,
                const std::vector<double> &candidate);

    /// The judgement on a candidate compared with a baseline.
    enum class ComparisonVerdict : std::uint8_t
    {
        /// The candidate takes less time by more than the smallest effect of
        /// interest.
        kFaster,
        /// The candidate takes more time by more than that.
        kSlower,
        /// Any difference is within the smallest effect of interest.
        kEquivalent,
        /// The samples do not settle it; more of them may.
        kUndecided,
    };

    /// "faster", "slower", "equivalent" or "undecided".
    [[nodiscard]] std::string_view
    ComparisonVerdictName(ComparisonVerdict verdict) noexcept;

    /// What CompareSamples regards as a difference worth reporting.
    struct ComparisonOptions final
    {
        /// The smallest relative shift of interest, 0.03 for 3%; 0 or more.
        double smallestEffect = 0.03;
        /// Samples each side needs for a verdict other than undecided.
        std::size_t minimumSamples = 8;
        /// For the interval of the shift; `1 - confidence` is also the level
        /// the Mann-Whitney p-value has to be below.
        BootstrapOptions bootstrap;
    };

    /// Everything Catch3 knows about the difference between two sides.
    struct SampleComparison final
    {
        /// kTooFewSamples when a side has fewer than `minimumSamples`;
        /// kInvalidArgument for an option out of range. The parts carry their
        /// own status.
        StatisticStatus status = StatisticStatus::kTooFewSamples;
        MannWhitneyResult mannWhitney;
        WelchResult welch;
        ShiftEstimate shift;
        CliffsDeltaResult cliffsDelta;
        /// With s the smallest effect of interest, the relative shift decides:
        /// faster when its whole interval lies below -s and slower when it
        /// lies above s, both only when Mann-Whitney also finds a difference;
        /// equivalent when the interval lies within -s and s; undecided
        /// otherwise, and whenever the status is not kOk.
        ComparisonVerdict verdict = ComparisonVerdict::kUndecided;
    };

    [[nodiscard]] SampleComparison
    CompareSamples(const std::vector<double> &baseline,
                   const std::vector<double> &candidate,
                   const ComparisonOptions &options = {});

    /// What DiagnoseSamples looks for.
    struct DiagnosisOptions final
    {
        /// Differences up to this one say nothing, such as the resolution of
        /// the clock divided by the iterations of a sample. 0 treats the
        /// samples as continuous, and samples on a coarse grid may then look
        /// like several modes.
        double granularity = 0.0;
        /// A trend is reported below this Mann-Kendall p-value ...
        double driftSignificance = 0.01;
        /// ... when the last third of the samples also differs from the first
        /// by this fraction of the median.
        double driftSmallestChange = 0.02;
    };

    /// Signs that the samples of one benchmark are not draws from one stable
    /// distribution, so that their summary and interval mislead. These are
    /// hints: not finding one proves nothing.
    struct SampleDiagnosis final
    {
        /// kTooFewSamples below 20 samples; kZeroVariance for equal samples,
        /// which make one mode and no drift.
        StatisticStatus status = StatisticStatus::kTooFewSamples;
        /// Peaks of a kernel density estimate that a clear valley separates
        /// (its density at most half the lower peak) and that hold at least a
        /// tenth of the samples, and 4 of them, each. The estimate is made on
        /// a logarithmic scale when every sample is positive.
        std::vector<double> modes;
        bool multimodal = false;
        /// The Mann-Kendall statistic as a normal deviate, positive for a
        /// rising trend. The test assumes that samples do not depend on each
        /// other.
        double driftScore = std::numeric_limits<double>::quiet_NaN();
        double driftPValue = std::numeric_limits<double>::quiet_NaN();
        /// Median of the last third minus median of the first, over the median
        /// of all; NaN when that is not positive.
        double driftRelativeChange = std::numeric_limits<double>::quiet_NaN();
        bool drifting = false;
    };

    /// Look for several modes, and for a trend over the samples in the order
    /// they were measured.
    [[nodiscard]] SampleDiagnosis
    DiagnoseSamples(const std::vector<double> &samplesInOrder,
                    const DiagnosisOptions &options = {});
} // namespace Canonique::Catch3
