// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// What a run of benchmarks found. A value that cannot be known is empty and
/// comes with a reason; it is never 0 for lack of anything better.

#include <Canonique/Catch3/Benchmark/Clock.hpp>
#include <Canonique/Catch3/Benchmark/Counters.hpp>
#include <Canonique/Catch3/Benchmark/Environment.hpp>
#include <Canonique/Catch3/Benchmark/Stats.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Canonique::Catch3
{
    /// A place in the source.
    struct BenchLine final
    {
        const char *file = "";
        int line = 0;

        /// The place of the call, also when used as a default argument.
        [[nodiscard]] static constexpr BenchLine
        Here(const char *sourceFile = __builtin_FILE(),
             int sourceLine = __builtin_LINE()) noexcept
        {
            return { sourceFile, sourceLine };
        }
    };

    /// What a throughput counts.
    enum class BenchUnit : std::uint8_t
    {
        kIterations,
        /// Needs bytesPerIteration().
        kBytes,
        /// Needs itemsPerIteration().
        kItems,
    };

    /// What a budget limits.
    enum class BenchBudgetKind : std::uint8_t
    {
        /// No allocation in any measured loop.
        kZeroAllocations,
        /// The median time of an iteration, in nanoseconds, at most the limit.
        kMaximumLatency,
        /// The throughput, per second, at least the limit.
        kMinimumThroughput,
    };

    /// A limit a benchmark has to keep.
    struct BenchBudget final
    {
        BenchBudgetKind kind = BenchBudgetKind::kZeroAllocations;
        double limit = 0.0;
        /// What kMinimumThroughput counts.
        BenchUnit unit = BenchUnit::kIterations;
        /// Where it was asked for; a failure is reported there.
        BenchLine line;
    };

    /// Whether a budget was kept.
    enum class BenchBudgetStatus : std::uint8_t
    {
        kPassed,
        kFailed,
        /// The value could not be known. It does not pass.
        kUnknown,
    };

    /// A budget held against one result.
    struct BenchBudgetResult final
    {
        BenchBudget budget;
        BenchBudgetStatus status = BenchBudgetStatus::kUnknown;
        /// The value held against the limit: allocations per iteration,
        /// nanoseconds or a throughput. Empty for kUnknown.
        std::optional<double> actual;
        /// Why the status is kUnknown.
        std::string reason;
    };

    /// Whether the time of a benchmark means anything.
    enum class BenchTimeStatus : std::uint8_t
    {
        kOk,
        /// In most epochs the work did not exceed the cost of measuring it, as
        /// when the optimizer removed it.
        kWithinOverhead,
        /// In most epochs what was left was shorter than one step of the
        /// clock: measure more iterations.
        kBelowResolution,
    };

    /// Why a benchmark took no more epochs.
    enum class BenchStopReason : std::uint8_t
    {
        /// The number of epochs that was asked for.
        kEpochs,
        /// Every median was as precise as asked.
        kPrecision,
        /// The minimum time passed and no precision was asked.
        kMinimumTime,
        kMaximumTime,
        kMaximumEpochs,
    };

    /// What the allocator did in the timed loops, over every thread.
    struct BenchAllocations final
    {
        std::uint64_t allocations = 0;
        double allocationsPerIteration = 0.0;
        double freesPerIteration = 0.0;
        double bytesPerIteration = 0.0;
        /// The most one thread held at a time in one loop; empty where the
        /// allocator cannot tell.
        std::optional<std::uint64_t> peakLiveBytes;
    };

    /// One counter of the processor or the system.
    struct BenchCounter final
    {
        /// The mean over the iterations of the epochs that counted it.
        std::optional<double> perIteration;
        CounterStatus status = CounterStatus::kNotStarted;
        /// Why there is no value.
        std::string reason;
        CounterScope scope = CounterScope::kThread;
        bool includesKernel = false;
        /// The smallest share of a loop the processor counted; below 1 the
        /// value is an estimate.
        double countedFraction = 1.0;
        /// The measured loops behind the value, one for each epoch and thread.
        std::size_t countedLoops = 0;
    };

    /// One candidate, one type, one set of parameters, one number of threads.
    struct BenchResult final
    {
        std::string name;
        bool baseline = false;
        /// Iterations of one epoch on one thread.
        std::uint64_t iterations = 0;
        /// Iterations of all measured epochs and threads.
        std::uint64_t totalIterations = 0;

        /// Nanoseconds for one iteration in each epoch, in the order measured,
        /// with the cost of measuring taken off. With threads, the mean over
        /// the threads.
        std::vector<double> samples;
        SampleSummary summary;
        /// BCa bootstrap interval of the median.
        ConfidenceInterval interval;
        SampleDiagnosis diagnosis;
        BenchTimeStatus timeStatus = BenchTimeStatus::kOk;
        std::size_t epochsWithinOverhead = 0;
        std::size_t epochsBelowResolution = 0;
        /// The median of the samples; empty unless timeStatus is kOk.
        std::optional<double> nanosecondsPerIteration;

        /// With threads, of all threads together.
        std::optional<double> iterationsPerSecond;
        std::optional<double> bytesPerSecond;
        std::optional<double> itemsPerSecond;
        /// Why iterationsPerSecond is empty.
        std::string throughputReason;

        std::optional<BenchAllocations> allocations;
        /// Why allocations is empty.
        std::string allocationsReason;

        /// Indexed by the value of Counter.
        std::array<BenchCounter, kCounterCount> counters{};
        std::optional<double> instructionsPerCycle;

        /// With threads, the samples of each thread summarized, by its number;
        /// its percentile99 is the tail of that thread.
        std::vector<SampleSummary> threadSummaries;
        /// With threads, the throughput of each thread as a share of that of a
        /// single thread: 1 is perfect scaling.
        std::optional<double> scalingEfficiency;
        /// Why there is no scalingEfficiency.
        std::string scalingReason;

        /// The comparison with the baseline of the group.
        std::optional<SampleComparison> comparison;
        /// Why there is no comparison.
        std::string comparisonReason;

        std::vector<BenchBudgetResult> budgets;

        /// The reading of `counter`.
        [[nodiscard]] const BenchCounter &
        Of(Counter counter) const noexcept
        {
            return counters[static_cast<std::size_t>(counter)];
        }
    };

    /// The candidates measured under the same conditions, epochs interleaved.
    struct BenchCell final
    {
        /// The type of types(), or empty.
        std::string type;
        std::vector<std::int64_t> arguments;
        /// The number of threads, when threads() was asked.
        std::optional<std::size_t> threads;
        /// Measured epochs of each candidate.
        std::size_t epochs = 0;
        BenchStopReason stopReason = BenchStopReason::kEpochs;
        /// In the order the candidates were added.
        std::vector<BenchResult> results;

        /// The result of that name, or null.
        [[nodiscard]] const BenchResult *
        Find(std::string_view name) const noexcept;
    };

    /// Everything one run measured.
    struct BenchReport final
    {
        std::string name;
        std::uint64_t seed = 0;
        ClockCalibration calibration;
        /// Of the intervals.
        double confidence = 0.95;
        /// The smallest relative difference from a baseline that counted.
        double threshold = 0.03;
        /// The audit of the environment the run took place in.
        std::vector<EnvironmentFinding> environment;
        /// By type, then parameters, then number of threads.
        std::vector<BenchCell> cells;

        /// Every budget was kept. An unknown one was not.
        [[nodiscard]] bool
        Passed() const noexcept;
    };
} // namespace Canonique::Catch3
