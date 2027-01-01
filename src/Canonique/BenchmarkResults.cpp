// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// From the epochs of a run to the numbers of its report. Every ratio here is
// of sums taken over the same loops, and a number that cannot be had is left
// empty with the reason.

#include <Canonique/Catch3/Benchmark/Allocations.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "BenchmarkEngine.hpp"

namespace Canonique::Catch3
{
    const BenchResult *
    BenchCell::Find(std::string_view name) const noexcept
    {
        const auto found = std::find_if(results.begin(),
                                        results.end(),
                                        [name](const BenchResult &result) {
                                            return result.name == name;
                                        });
        return found == results.end() ? nullptr : &*found;
    }

    bool
    BenchReport::Passed() const noexcept
    {
        for (const auto &cell : cells)
        {
            for (const auto &result : cell.results)
            {
                for (const auto &budget : result.budgets)
                {
                    if (budget.status != BenchBudgetStatus::kPassed)
                    {
                        return false;
                    }
                }
            }
        }
        return true;
    }
} // namespace Canonique::Catch3

namespace Canonique::Catch3::Detail
{
    namespace
    {
        [[nodiscard]] std::uint64_t
        AddSaturating(std::uint64_t left, std::uint64_t right) noexcept
        {
            constexpr auto kLargest = UINT64_MAX;
            return right > kLargest - left ? kLargest : left + right;
        }

        void
        TallyAllocations(BenchTally &tally, const BenchEpoch &epoch) noexcept
        {
            if (!epoch.allocations)
            {
                tally.allocationsUnknown = true;
                return;
            }
            const AllocationCounts &counts = *epoch.allocations;
            tally.allocations
                = AddSaturating(tally.allocations, counts.allocations);
            tally.frees = AddSaturating(tally.frees, counts.frees);
            tally.bytes = AddSaturating(tally.bytes, counts.bytes);
            if (counts.peakLiveBytes)
            {
                tally.peakLiveBytes
                    = std::max(tally.peakLiveBytes, *counts.peakLiveBytes);
            }
            else
            {
                tally.peakUnknown = true;
            }
        }

        void
        TallyCounters(BenchTally &tally,
                      const CounterReadings &readings,
                      std::uint64_t iterations) noexcept
        {
            for (std::size_t index = 0; index < kCounterCount; ++index)
            {
                const CounterReading &reading = readings.readings[index];
                BenchCounterTally &counter = tally.counters[index];
                counter.scope = reading.scope;
                if (!reading.value)
                {
                    counter.failure = reading.status;
                    continue;
                }
                // The iterations of exactly the loops behind the sum.
                counter.sum += static_cast<double>(*reading.value);
                counter.iterations
                    = AddSaturating(counter.iterations, iterations);
                ++counter.loops;
                counter.includesKernel = reading.includesKernel;
                counter.countedFraction = std::min(counter.countedFraction,
                                                   reading.countedFraction);
            }
            if (readings.InstructionsPerCycle())
            {
                tally.instructions += static_cast<double>(
                    *readings[Counter::kInstructions].value);
                tally.cycles
                    += static_cast<double>(*readings[Counter::kCycles].value);
            }
        }

        void
        FinishTime(BenchResult &result,
                   const BenchOptions &options,
                   const ClockCalibration &calibration)
        {
            BootstrapOptions bootstrap;
            bootstrap.confidence = options.confidence;
            bootstrap.seed = options.seed;
            result.summary = SummarizeSamples(result.samples);
            result.interval = BootstrapInterval(result.samples,
                                                BootstrapStatistic::kMedian,
                                                bootstrap);
            DiagnosisOptions diagnosis;
            diagnosis.granularity = calibration.resolution
                                    / static_cast<double>(result.iterations);
            result.diagnosis = DiagnoseSamples(result.samples, diagnosis);

            const std::size_t epochs = result.samples.size();
            if (result.epochsWithinOverhead > epochs / 2U
                || !(result.summary.median > 0.0))
            {
                result.timeStatus = BenchTimeStatus::kWithinOverhead;
            }
            else if (result.epochsBelowResolution > epochs / 2U)
            {
                result.timeStatus = BenchTimeStatus::kBelowResolution;
            }
            else
            {
                result.nanosecondsPerIteration = result.summary.median;
            }
        }

        void
        FinishThroughput(BenchResult &result,
                         const std::vector<double> &together,
                         const BenchOptions &options,
                         bool threaded)
        {
            if (!result.nanosecondsPerIteration)
            {
                result.throughputReason = BenchTimeReason(result.timeStatus);
                return;
            }
            if (!threaded)
            {
                result.iterationsPerSecond
                    = 1e9 / *result.nanosecondsPerIteration;
            }
            else if (together.size() > result.samples.size() / 2U)
            {
                result.iterationsPerSecond = Percentile(together, 50.0);
            }
            else
            {
                result.throughputReason = "the loops of all threads together "
                                          "were too short to time";
                return;
            }
            if (options.bytesPerIteration)
            {
                result.bytesPerSecond
                    = *result.iterationsPerSecond
                      * static_cast<double>(*options.bytesPerIteration);
            }
            if (options.itemsPerIteration)
            {
                result.itemsPerSecond
                    = *result.iterationsPerSecond
                      * static_cast<double>(*options.itemsPerIteration);
            }
        }

        void
        FinishAllocations(BenchResult &result,
                          const BenchTally &tally,
                          bool tracked)
        {
            if (!tracked)
            {
                result.allocationsReason = "allocations were not tracked";
                return;
            }
            if (tally.allocationsUnknown)
            {
                result.allocationsReason
                    = AllocationHooksInstalled()
                          ? "a loop could not count its allocations"
                          : "the program has no allocation hooks "
                            "(CATCH3_DEFINE_ALLOCATION_HOOKS)";
                return;
            }
            const auto iterations = static_cast<double>(result.totalIterations);
            BenchAllocations allocations;
            allocations.allocations = tally.allocations;
            allocations.allocationsPerIteration
                = static_cast<double>(tally.allocations) / iterations;
            allocations.freesPerIteration
                = static_cast<double>(tally.frees) / iterations;
            allocations.bytesPerIteration
                = static_cast<double>(tally.bytes) / iterations;
            if (!tally.peakUnknown)
            {
                allocations.peakLiveBytes = tally.peakLiveBytes;
            }
            result.allocations = allocations;
        }

        void
        FinishCounters(BenchResult &result,
                       const BenchTally &tally,
                       const BenchOptions &options,
                       std::size_t threads)
        {
            bool sharedRatio = false;
            for (std::size_t index = 0; index < kCounterCount; ++index)
            {
                const BenchCounterTally &from = tally.counters[index];
                BenchCounter &counter = result.counters[index];
                counter.scope = from.scope;
                if (!options.counters)
                {
                    counter.reason = "counters are switched off";
                    continue;
                }
                // Each thread read the total of all of them, over its own
                // span of time.
                if (threads > 1 && from.scope == CounterScope::kProcess)
                {
                    counter.status = CounterStatus::kUnsupported;
                    counter.reason = "counted for the whole process, which "
                                     "the threads share";
                    const auto which = static_cast<Counter>(index);
                    sharedRatio = sharedRatio || which == Counter::kCycles
                                  || which == Counter::kInstructions;
                    continue;
                }
                if (from.loops == 0)
                {
                    counter.status = from.failure;
                    counter.reason
                        = std::string(CounterStatusName(from.failure));
                    continue;
                }
                counter.status = CounterStatus::kOk;
                counter.perIteration
                    = from.sum / static_cast<double>(from.iterations);
                counter.includesKernel = from.includesKernel;
                counter.countedFraction = from.countedFraction;
                counter.countedLoops = from.loops;
            }
            if (!sharedRatio && tally.cycles > 0.0)
            {
                result.instructionsPerCycle = tally.instructions / tally.cycles;
            }
        }

        [[nodiscard]] std::string_view
        UnitName(BenchUnit unit) noexcept
        {
            switch (unit)
            {
                case BenchUnit::kIterations:
                    return "iterations";
                case BenchUnit::kBytes:
                    return "bytes";
                case BenchUnit::kItems:
                    return "items";
            }
            return "units";
        }

        [[nodiscard]] BenchBudgetResult
        JudgeBudget(const BenchBudget &budget,
                    const BenchResult &result,
                    const BenchOptions &options)
        {
            BenchBudgetResult judged;
            judged.budget = budget;
            bool kept = false;
            switch (budget.kind)
            {
                case BenchBudgetKind::kZeroAllocations:
                    if (result.allocations)
                    {
                        judged.actual
                            = result.allocations->allocationsPerIteration;
                        kept = result.allocations->allocations == 0;
                    }
                    else
                    {
                        judged.reason = result.allocationsReason;
                    }
                    break;
                case BenchBudgetKind::kMaximumLatency:
                    if (result.nanosecondsPerIteration)
                    {
                        judged.actual = result.nanosecondsPerIteration;
                        kept = *judged.actual <= budget.limit;
                    }
                    else
                    {
                        judged.reason = BenchTimeReason(result.timeStatus);
                    }
                    break;
                case BenchBudgetKind::kMinimumThroughput:
                    if (budget.unit == BenchUnit::kBytes
                        && !options.bytesPerIteration)
                    {
                        judged.reason = "bytesPerIteration() was not given";
                    }
                    else if (budget.unit == BenchUnit::kItems
                             && !options.itemsPerIteration)
                    {
                        judged.reason = "itemsPerIteration() was not given";
                    }
                    else
                    {
                        judged.actual = result.iterationsPerSecond;
                        if (budget.unit == BenchUnit::kBytes)
                        {
                            judged.actual = result.bytesPerSecond;
                        }
                        else if (budget.unit == BenchUnit::kItems)
                        {
                            judged.actual = result.itemsPerSecond;
                        }
                        if (judged.actual)
                        {
                            kept = *judged.actual >= budget.limit;
                        }
                        else
                        {
                            judged.reason = result.throughputReason;
                        }
                    }
                    break;
            }
            if (judged.actual)
            {
                judged.status = kept ? BenchBudgetStatus::kPassed
                                     : BenchBudgetStatus::kFailed;
            }
            return judged;
        }

        [[nodiscard]] std::string
        Describe(const BenchBudgetResult &judged,
                 const BenchResult &result,
                 const BenchCell &cell,
                 const std::string &benchmark)
        {
            std::ostringstream text;
            text << "benchmark \"" << benchmark << '"';
            if (result.name != benchmark)
            {
                text << ", candidate \"" << result.name << '"';
            }
            if (!cell.type.empty())
            {
                text << ", type " << cell.type;
            }
            if (!cell.arguments.empty())
            {
                text << ", parameters";
                for (const auto argument : cell.arguments)
                {
                    text << ' ' << argument;
                }
            }
            if (cell.threads)
            {
                text << ", threads " << *cell.threads;
            }
            const BenchBudget &budget = judged.budget;
            switch (budget.kind)
            {
                case BenchBudgetKind::kZeroAllocations:
                    text << ": no allocation";
                    break;
                case BenchBudgetKind::kMaximumLatency:
                    text << ": at most " << budget.limit << " ns per iteration";
                    break;
                case BenchBudgetKind::kMinimumThroughput:
                    text << ": at least " << budget.limit << ' '
                         << UnitName(budget.unit) << " per second";
                    break;
            }
            if (!judged.actual)
            {
                text << ": unknown, because " << judged.reason;
                return text.str();
            }
            text << (judged.status == BenchBudgetStatus::kPassed ? ": kept"
                                                                 : ": broken")
                 << ", measured " << *judged.actual;
            if (budget.kind == BenchBudgetKind::kZeroAllocations)
            {
                text << " allocations per iteration";
            }
            return text.str();
        }
    } // namespace

    std::string
    BenchTimeReason(BenchTimeStatus status)
    {
        switch (status)
        {
            case BenchTimeStatus::kOk:
                break;
            case BenchTimeStatus::kWithinOverhead:
                return "the work cannot be told apart from the empty loop; is "
                       "it optimized away?";
            case BenchTimeStatus::kBelowResolution:
                return "an epoch is shorter than one step of the clock; "
                       "measure more iterations";
        }
        return {};
    }

    void
    TallyBenchEpoch(BenchTally &tally,
                    const std::vector<BenchContext> &threads,
                    const ClockCalibration &calibration)
    {
        const std::uint64_t iterations = threads.front().iterations;
        tally.threadSamples.resize(threads.size());
        double sum = 0.0;
        bool within = false;
        bool below = false;
        std::int64_t first = INT64_MAX;
        std::int64_t last = INT64_MIN;
        for (std::size_t index = 0; index < threads.size(); ++index)
        {
            const BenchEpoch &epoch = threads[index].epoch;
            const CorrectedTime time
                = CorrectForOverhead(epoch.end - epoch.start,
                                     iterations,
                                     calibration);
            sum += time.nanosecondsPerIteration;
            within = within || time.withinOverhead;
            below = below || time.belowResolution;
            tally.threadSamples[index].push_back(time.nanosecondsPerIteration);
            first = std::min(first, epoch.start);
            last = std::max(last, epoch.end);
            tally.totalIterations
                = AddSaturating(tally.totalIterations, iterations);
            if (threads[index].trackAllocations)
            {
                TallyAllocations(tally, epoch);
            }
            TallyCounters(tally, epoch.counters, iterations);
        }
        const auto count = static_cast<double>(threads.size());
        tally.samples.push_back(sum / count);
        tally.withinOverhead += within ? 1U : 0U;
        tally.belowResolution += below ? 1U : 0U;

        // From the first start to the last end, every thread did its
        // iterations.
        const CorrectedTime together
            = CorrectForOverhead(last - first, iterations, calibration);
        if (!together.withinOverhead && !together.belowResolution
            && together.nanosecondsPerIteration > 0.0)
        {
            tally.throughputs.push_back(count * 1e9
                                        / together.nanosecondsPerIteration);
        }
    }

    void
    FinishBenchResult(BenchResult &result,
                      BenchTally &&tally,
                      const BenchOptions &options,
                      const ClockCalibration &calibration,
                      std::optional<std::size_t> threads,
                      bool tracked)
    {
        result.samples = std::move(tally.samples);
        result.totalIterations = tally.totalIterations;
        result.epochsWithinOverhead = tally.withinOverhead;
        result.epochsBelowResolution = tally.belowResolution;
        FinishTime(result, options, calibration);
        FinishThroughput(result,
                         tally.throughputs,
                         options,
                         threads.has_value());
        FinishAllocations(result, tally, tracked);
        FinishCounters(result, tally, options, threads.value_or(1));
        if (threads)
        {
            for (const auto &samples : tally.threadSamples)
            {
                result.threadSummaries.push_back(SummarizeSamples(samples));
            }
        }
    }

    void
    CompareBenchCell(BenchCell &cell, const BenchOptions &options, bool group)
    {
        const auto baseline = std::find_if(cell.results.begin(),
                                           cell.results.end(),
                                           [](const BenchResult &result) {
                                               return result.baseline;
                                           });
        ComparisonOptions comparison;
        comparison.smallestEffect = options.threshold;
        comparison.bootstrap.confidence = options.confidence;
        comparison.bootstrap.seed = options.seed;
        for (auto &result : cell.results)
        {
            if (!group)
            {
                result.comparisonReason = "the benchmark is in no group";
            }
            else if (baseline == cell.results.end())
            {
                result.comparisonReason = "the group has no baseline";
            }
            else if (result.baseline)
            {
                result.comparisonReason = "it is the baseline";
            }
            else if (!baseline->nanosecondsPerIteration)
            {
                result.comparisonReason
                    = "the time of the baseline is unknown: "
                      + BenchTimeReason(baseline->timeStatus);
            }
            else if (!result.nanosecondsPerIteration)
            {
                result.comparisonReason = "the time is unknown: "
                                          + BenchTimeReason(result.timeStatus);
            }
            else
            {
                result.comparison = CompareSamples(baseline->samples,
                                                   result.samples,
                                                   comparison);
            }
        }
    }

    void
    ScaleBenchCells(BenchCell *first, std::size_t count)
    {
        const BenchCell *single = nullptr;
        for (std::size_t index = 0; index < count; ++index)
        {
            if (first[index].threads == std::size_t{ 1 })
            {
                single = first + index;
                break;
            }
        }
        for (std::size_t index = 0; index < count; ++index)
        {
            BenchCell &cell = first[index];
            for (std::size_t entry = 0; entry < cell.results.size(); ++entry)
            {
                BenchResult &result = cell.results[entry];
                if (!cell.threads)
                {
                    result.scalingReason = "threads() was not asked";
                }
                else if (single == nullptr)
                {
                    result.scalingReason = "there is no run with 1 thread";
                }
                else if (!single->results[entry].iterationsPerSecond)
                {
                    result.scalingReason
                        = "the throughput with 1 thread is unknown";
                }
                else if (!result.iterationsPerSecond)
                {
                    result.scalingReason = "the throughput is unknown";
                }
                else
                {
                    result.scalingEfficiency
                        = *result.iterationsPerSecond
                          / (static_cast<double>(*cell.threads)
                             * *single->results[entry].iterationsPerSecond);
                }
            }
        }
    }

    void
    JudgeBenchCell(BenchCell &cell,
                   const BenchOptions &options,
                   const std::string &benchmark,
                   BenchSystem &system)
    {
        for (auto &result : cell.results)
        {
            for (const auto &budget : options.budgets)
            {
                result.budgets.push_back(JudgeBudget(budget, result, options));
                if (system.Settings().noAssert)
                {
                    continue;
                }
                const BenchBudgetResult &judged = result.budgets.back();
                system.Report(budget.line,
                              judged.status == BenchBudgetStatus::kPassed,
                              Describe(judged, result, cell, benchmark));
            }
        }
    }
} // namespace Canonique::Catch3::Detail
