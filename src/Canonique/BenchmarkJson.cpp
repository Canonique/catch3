// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// From a BenchReport to its catch3-bench entry. A value that is not known has
// no member, and where a reason exists a member says it; JSON has no NaN, so a
// number that is not finite is not known.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "BenchmarkEngine.hpp"
#include "Runner/BenchmarkReport.hpp"

namespace Canonique::Catch3::Detail
{
    namespace
    {
        using Progmasoft::Catch3::Runner::JsonValue;
        using Runner::ValidUtf8;

        void
        SetText(JsonValue &object, std::string_view key, std::string_view text)
        {
            object.Set(key, ValidUtf8(text));
        }

        void
        SetReason(JsonValue &object,
                  std::string_view key,
                  std::string_view reason)
        {
            if (!reason.empty())
            {
                SetText(object, key, reason);
            }
        }

        void
        SetNumber(JsonValue &object, std::string_view key, double number)
        {
            if (std::isfinite(number))
            {
                object.Set(key, number);
            }
        }

        void
        SetNumber(JsonValue &object,
                  std::string_view key,
                  const std::optional<double> &number)
        {
            if (number)
            {
                SetNumber(object, key, *number);
            }
        }

        std::string_view
        TimeStatusName(BenchTimeStatus status) noexcept
        {
            switch (status)
            {
                case BenchTimeStatus::kOk:
                    return "ok";
                case BenchTimeStatus::kWithinOverhead:
                    return "within-overhead";
                case BenchTimeStatus::kBelowResolution:
                    return "below-resolution";
            }
            return "ok";
        }

        std::string_view
        StopReasonName(BenchStopReason reason) noexcept
        {
            switch (reason)
            {
                case BenchStopReason::kEpochs:
                    return "epochs";
                case BenchStopReason::kPrecision:
                    return "precision";
                case BenchStopReason::kMinimumTime:
                    return "min-time";
                case BenchStopReason::kMaximumTime:
                    return "max-time";
                case BenchStopReason::kMaximumEpochs:
                    return "max-epochs";
            }
            return "epochs";
        }

        JsonValue
        Summary(const SampleSummary &summary)
        {
            JsonValue object = JsonValue::Object();
            SetNumber(object, "minimum", summary.minimum);
            SetNumber(object, "lowerQuartile", summary.lowerQuartile);
            SetNumber(object, "median", summary.median);
            SetNumber(object, "upperQuartile", summary.upperQuartile);
            SetNumber(object, "p90", summary.percentile90);
            SetNumber(object, "p95", summary.percentile95);
            SetNumber(object, "p99", summary.percentile99);
            SetNumber(object, "p999", summary.percentile999);
            SetNumber(object, "maximum", summary.maximum);
            SetNumber(object, "mean", summary.mean);
            SetNumber(object, "standardDeviation", summary.standardDeviation);
            SetNumber(object,
                      "medianAbsoluteDeviation",
                      summary.medianAbsoluteDeviation);
            SetNumber(object, "interquartileRange", summary.interquartileRange);
            return object;
        }

        void
        SetTime(JsonValue &object, const BenchResult &result)
        {
            object.Set("timeStatus", TimeStatusName(result.timeStatus));
            object.Set("epochsWithinOverhead", result.epochsWithinOverhead);
            object.Set("epochsBelowResolution", result.epochsBelowResolution);
            if (result.timeStatus != BenchTimeStatus::kOk)
            {
                // Statistics of times that mean nothing mean nothing.
                SetText(object,
                        "timeReason",
                        BenchTimeReason(result.timeStatus));
                return;
            }
            SetNumber(object,
                      "nanosecondsPerIteration",
                      result.nanosecondsPerIteration);
            const ConfidenceInterval &interval = result.interval;
            if (std::isfinite(interval.lower) && std::isfinite(interval.upper))
            {
                JsonValue bounds = JsonValue::Object();
                bounds.Set("lower", interval.lower);
                bounds.Set("upper", interval.upper);
                object.Set("interval", std::move(bounds));
            }
            else
            {
                SetText(object,
                        "intervalReason",
                        StatisticStatusName(interval.status));
            }
            object.Set("summary", Summary(result.summary));

            const SampleDiagnosis &diagnosis = result.diagnosis;
            if (diagnosis.status != StatisticStatus::kOk
                && diagnosis.status != StatisticStatus::kZeroVariance)
            {
                SetText(object,
                        "diagnosisReason",
                        StatisticStatusName(diagnosis.status));
                return;
            }
            JsonValue found = JsonValue::Object();
            found.Set("multimodal", diagnosis.multimodal);
            JsonValue modes = JsonValue::Array();
            for (const double mode : diagnosis.modes)
            {
                if (std::isfinite(mode))
                {
                    modes.Append(mode);
                }
            }
            found.Set("modes", std::move(modes));
            found.Set("drifting", diagnosis.drifting);
            SetNumber(found, "driftPValue", diagnosis.driftPValue);
            SetNumber(found,
                      "driftRelativeChange",
                      diagnosis.driftRelativeChange);
            object.Set("diagnosis", std::move(found));
        }

        void
        SetAllocations(JsonValue &object, const BenchResult &result)
        {
            if (!result.allocations)
            {
                SetReason(object,
                          "allocationsReason",
                          result.allocationsReason);
                return;
            }
            const BenchAllocations &from = *result.allocations;
            JsonValue allocations = JsonValue::Object();
            allocations.Set("count", from.allocations);
            SetNumber(allocations,
                      "perIteration",
                      from.allocationsPerIteration);
            SetNumber(allocations, "freesPerIteration", from.freesPerIteration);
            SetNumber(allocations, "bytesPerIteration", from.bytesPerIteration);
            if (from.peakLiveBytes)
            {
                allocations.Set("peakLiveBytes", *from.peakLiveBytes);
            }
            object.Set("allocations", std::move(allocations));
        }

        JsonValue
        Counters(const BenchResult &result)
        {
            JsonValue counters = JsonValue::Array();
            for (std::size_t index = 0; index < kCounterCount; ++index)
            {
                const BenchCounter &from = result.counters[index];
                JsonValue counter = JsonValue::Object();
                counter.Set("name", CounterName(static_cast<Counter>(index)));
                counter.Set("scope",
                            from.scope == CounterScope::kProcess ? "process"
                                                                 : "thread");
                if (from.perIteration && std::isfinite(*from.perIteration))
                {
                    counter.Set("perIteration", *from.perIteration);
                    counter.Set("includesKernel", from.includesKernel);
                    SetNumber(counter, "countedFraction", from.countedFraction);
                    counter.Set("countedLoops", from.countedLoops);
                }
                else
                {
                    SetReason(counter, "reason", from.reason);
                }
                counters.Append(std::move(counter));
            }
            return counters;
        }

        void
        SetComparison(JsonValue &object, const BenchResult &result)
        {
            if (!result.comparison)
            {
                SetReason(object, "comparisonReason", result.comparisonReason);
                return;
            }
            const SampleComparison &from = *result.comparison;
            JsonValue comparison = JsonValue::Object();
            comparison.Set("verdict", ComparisonVerdictName(from.verdict));
            if (from.status != StatisticStatus::kOk)
            {
                SetText(comparison, "reason", StatisticStatusName(from.status));
            }
            SetNumber(comparison, "relativeChange", from.shift.relativeShift);
            SetNumber(comparison, "relativeLower", from.shift.relativeLower);
            SetNumber(comparison, "relativeUpper", from.shift.relativeUpper);
            SetNumber(comparison, "shiftNanoseconds", from.shift.shift);
            SetNumber(comparison, "pValue", from.mannWhitney.pValue);
            SetNumber(comparison, "welchPValue", from.welch.pValue);
            if (std::isfinite(from.cliffsDelta.delta))
            {
                comparison.Set("cliffsDelta", from.cliffsDelta.delta);
                comparison.Set("effectSize",
                               EffectSizeName(from.cliffsDelta.size));
            }
            object.Set("comparison", std::move(comparison));
        }

        std::string_view
        UnitName(BenchUnit unit) noexcept
        {
            switch (unit)
            {
                case BenchUnit::kIterations:
                    break;
                case BenchUnit::kBytes:
                    return "bytes";
                case BenchUnit::kItems:
                    return "items";
            }
            return "iterations";
        }

        std::string_view
        BudgetStatusName(BenchBudgetStatus status) noexcept
        {
            switch (status)
            {
                case BenchBudgetStatus::kUnknown:
                    break;
                case BenchBudgetStatus::kPassed:
                    return "passed";
                case BenchBudgetStatus::kFailed:
                    return "failed";
            }
            return "unknown";
        }

        JsonValue
        Budget(const BenchBudgetResult &from)
        {
            JsonValue budget = JsonValue::Object();
            switch (from.budget.kind)
            {
                case BenchBudgetKind::kZeroAllocations:
                    budget.Set("kind", "zero-allocations");
                    break;
                case BenchBudgetKind::kMaximumLatency:
                    budget.Set("kind", "max-latency");
                    SetNumber(budget, "limit", from.budget.limit);
                    break;
                case BenchBudgetKind::kMinimumThroughput:
                    budget.Set("kind", "min-throughput");
                    SetNumber(budget, "limit", from.budget.limit);
                    budget.Set("unit", UnitName(from.budget.unit));
                    break;
            }
            budget.Set("status", BudgetStatusName(from.status));
            SetNumber(budget, "actual", from.actual);
            SetReason(budget, "reason", from.reason);
            SetText(budget, "file", from.budget.line.file);
            budget.Set("line", from.budget.line.line);
            return budget;
        }

        JsonValue
        Result(const BenchResult &result)
        {
            JsonValue object = JsonValue::Object();
            SetText(object, "name", result.name);
            object.Set("baseline", result.baseline);
            object.Set("iterations", result.iterations);
            object.Set("totalIterations", result.totalIterations);
            object.Set("samples", result.samples.size());
            SetTime(object, result);
            SetNumber(object,
                      "iterationsPerSecond",
                      result.iterationsPerSecond);
            SetNumber(object, "bytesPerSecond", result.bytesPerSecond);
            SetNumber(object, "itemsPerSecond", result.itemsPerSecond);
            SetReason(object, "throughputReason", result.throughputReason);
            SetAllocations(object, result);
            object.Set("counters", Counters(result));
            SetNumber(object,
                      "instructionsPerCycle",
                      result.instructionsPerCycle);
            if (!result.threadSummaries.empty())
            {
                JsonValue threads = JsonValue::Array();
                for (const SampleSummary &summary : result.threadSummaries)
                {
                    threads.Append(Summary(summary));
                }
                object.Set("threadSummaries", std::move(threads));
            }
            SetNumber(object, "scalingEfficiency", result.scalingEfficiency);
            SetReason(object, "scalingReason", result.scalingReason);
            SetComparison(object, result);
            JsonValue budgets = JsonValue::Array();
            for (const BenchBudgetResult &budget : result.budgets)
            {
                budgets.Append(Budget(budget));
            }
            object.Set("budgets", std::move(budgets));
            // Last, so that what is read by eye comes first. A comparison with
            // this run needs them.
            JsonValue samples = JsonValue::Array();
            for (const double sample : result.samples)
            {
                if (std::isfinite(sample))
                {
                    samples.Append(sample);
                }
            }
            object.Set("sampleNanoseconds", std::move(samples));
            return object;
        }

        JsonValue
        Cell(const BenchCell &from)
        {
            JsonValue cell = JsonValue::Object();
            SetReason(cell, "type", from.type);
            JsonValue arguments = JsonValue::Array();
            for (const std::int64_t argument : from.arguments)
            {
                // A double holds every whole number up to 2^53; beyond that
                // only the digits are exact.
                arguments.Append(
                    JsonValue::NumberFromText(std::to_string(argument),
                                              static_cast<double>(argument)));
            }
            cell.Set("arguments", std::move(arguments));
            if (from.threads)
            {
                cell.Set("threads", *from.threads);
            }
            cell.Set("epochs", from.epochs);
            cell.Set("stopReason", StopReasonName(from.stopReason));
            JsonValue results = JsonValue::Array();
            for (const BenchResult &result : from.results)
            {
                results.Append(Result(result));
            }
            cell.Set("results", std::move(results));
            return cell;
        }
    } // namespace

    void
    SetBenchTimeMembers(JsonValue &result, const BenchResult &from)
    {
        SetTime(result, from);
    }

    void
    SetBenchComparisonMembers(JsonValue &result, const BenchResult &from)
    {
        SetComparison(result, from);
    }

    JsonValue
    BenchEntryJson(const BenchReport &report)
    {
        JsonValue entry = JsonValue::Object();
        SetText(entry, "name", report.name);
        // As text: a seed needs all 64 bits.
        entry.Set("seed", std::to_string(report.seed));
        SetNumber(entry, "confidence", report.confidence);
        SetNumber(entry, "threshold", report.threshold);
        JsonValue clock = JsonValue::Object();
        SetNumber(clock,
                  "resolutionNanoseconds",
                  report.calibration.resolution);
        SetNumber(clock,
                  "measurementOverheadNanoseconds",
                  report.calibration.measurementOverhead);
        SetNumber(clock,
                  "iterationOverheadNanoseconds",
                  report.calibration.iterationOverhead);
        entry.Set("clock", std::move(clock));
        JsonValue environment = JsonValue::Array();
        for (const EnvironmentFinding &finding : report.environment)
        {
            JsonValue object = JsonValue::Object();
            object.Set("check", EnvironmentCheckName(finding.check));
            object.Set("verdict", EnvironmentVerdictName(finding.verdict));
            SetText(object, "detail", finding.detail);
            environment.Append(std::move(object));
        }
        entry.Set("environment", std::move(environment));
        JsonValue cells = JsonValue::Array();
        for (const BenchCell &cell : report.cells)
        {
            cells.Append(Cell(cell));
        }
        entry.Set("cells", std::move(cells));
        return entry;
    }
} // namespace Canonique::Catch3::Detail
