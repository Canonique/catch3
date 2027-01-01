// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// The CSV form of a catch3-bench document: every digit, in columns that are
// the same for every run.

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "BenchmarkReport.hpp"
#include "BenchmarkRows.hpp"

namespace Canonique::Catch3::Runner
{
    namespace
    {
        std::string
        CsvField(std::string_view text)
        {
            std::string field;
            bool quote
                = !text.empty() && (text.front() == ' ' || text.back() == ' ');
            for (const char character : text)
            {
                const auto code = static_cast<unsigned char>(character);
                if (character == '"')
                {
                    field += "\"\"";
                    quote = true;
                }
                else if (character == ',' || character == '\r'
                         || character == '\n' || character == '\t')
                {
                    field += character;
                    quote = true;
                }
                else if (code < 0x20U || code == 0x7FU)
                {
                    // RFC 4180 has no place for other control characters.
                    field += "\xEF\xBF\xBD";
                }
                else
                {
                    field += character;
                }
            }
            return quote ? "\"" + field + "\"" : field;
        }

        /// A member in the digits JSON has it in; empty when it is absent.
        std::string
        Exact(const JsonValue &object, std::string_view key)
        {
            const JsonValue &value = object[key];
            if (value.IsNull())
            {
                return {};
            }
            return value.IsString() ? value.AsString() : value.ToString();
        }

        std::string
        CounterReasons(const JsonValue &result)
        {
            std::string reasons;
            for (const auto &counter : result["counters"].Items())
            {
                if (Has(counter, "reason"))
                {
                    reasons += reasons.empty() ? "" : "; ";
                    reasons += counter["name"].AsString() + ": "
                               + counter["reason"].AsString();
                }
            }
            return reasons;
        }

        /// "failed" when any budget failed, else "unknown" when any is.
        std::string
        BudgetsVerdict(const JsonValue &result)
        {
            std::string verdict;
            for (const auto &budget : result["budgets"].Items())
            {
                const std::string &status = budget["status"].AsString();
                if (verdict.empty() || status == "failed"
                    || (status == "unknown" && verdict == "passed"))
                {
                    verdict = status;
                }
            }
            return verdict;
        }

        std::vector<std::pair<const char *, std::string>>
        CsvFields(const Row &row)
        {
            const JsonValue &entry = *row.entry;
            const JsonValue &cell = *row.cell;
            const JsonValue &result = *row.result;
            const JsonValue &allocations = result["allocations"];
            const JsonValue &comparison = result["comparison"];
            const JsonValue &against = result["baselineRun"];
            std::string lowest;
            std::string highest;
            double low = 0.0;
            double high = 0.0;
            for (const auto &median : result["processMedians"].Items())
            {
                const double value = median.AsNumber();
                if (lowest.empty() || value < low)
                {
                    low = value;
                    lowest = median.ToString();
                }
                if (highest.empty() || value > high)
                {
                    high = value;
                    highest = median.ToString();
                }
            }
            std::string processes = Exact(entry, "processes");
            if (processes.empty())
            {
                processes = "1";
            }
            const auto counted = [&](std::string_view name) {
                return Exact(Counted(result, name), "perIteration");
            };
            std::string arguments;
            for (const auto &argument : cell["arguments"].Items())
            {
                arguments += arguments.empty() ? "" : ";";
                arguments += argument.ToString();
            }
            std::string comparisonReason = Exact(result, "comparisonReason");
            if (comparisonReason.empty())
            {
                comparisonReason = Exact(comparison, "reason");
            }
            std::string timeReason = Exact(result, "timeReason");
            if (timeReason.empty())
            {
                timeReason = Exact(result, "intervalReason");
            }
            return {
                { "test", Exact(entry, "test") },
                { "benchmark", Exact(entry, "name") },
                { "candidate", Exact(result, "name") },
                { "baseline", Exact(result, "baseline") },
                { "type", Exact(cell, "type") },
                { "arguments", arguments },
                { "threads", Exact(cell, "threads") },
                { "epochs", Exact(cell, "epochs") },
                { "stop_reason", Exact(cell, "stopReason") },
                { "iterations", Exact(result, "iterations") },
                { "total_iterations", Exact(result, "totalIterations") },
                { "samples", Exact(result, "samples") },
                { "time_status", Exact(result, "timeStatus") },
                { "time_reason", timeReason },
                { "ns_per_iteration",
                  Exact(result, "nanosecondsPerIteration") },
                { "interval_lower_ns", Exact(result["interval"], "lower") },
                { "interval_upper_ns", Exact(result["interval"], "upper") },
                { "confidence", Exact(entry, "confidence") },
                { "iterations_per_second",
                  Exact(result, "iterationsPerSecond") },
                { "bytes_per_second", Exact(result, "bytesPerSecond") },
                { "items_per_second", Exact(result, "itemsPerSecond") },
                { "throughput_reason", Exact(result, "throughputReason") },
                { "allocations_per_iteration",
                  Exact(allocations, "perIteration") },
                { "frees_per_iteration",
                  Exact(allocations, "freesPerIteration") },
                { "bytes_allocated_per_iteration",
                  Exact(allocations, "bytesPerIteration") },
                { "peak_live_bytes", Exact(allocations, "peakLiveBytes") },
                { "allocations_reason", Exact(result, "allocationsReason") },
                { "cpu_time_ns", counted("cpu time") },
                { "cycles", counted("cycles") },
                { "instructions", counted("instructions") },
                { "branches", counted("branches") },
                { "branch_misses", counted("branch misses") },
                { "cache_misses", counted("cache misses") },
                { "page_faults", counted("page faults") },
                { "context_switches", counted("context switches") },
                { "counters_reason", CounterReasons(result) },
                { "instructions_per_cycle",
                  Exact(result, "instructionsPerCycle") },
                { "scaling_efficiency", Exact(result, "scalingEfficiency") },
                { "scaling_reason", Exact(result, "scalingReason") },
                { "verdict", Exact(comparison, "verdict") },
                { "relative_change", Exact(comparison, "relativeChange") },
                { "relative_lower", Exact(comparison, "relativeLower") },
                { "relative_upper", Exact(comparison, "relativeUpper") },
                { "p_value", Exact(comparison, "pValue") },
                { "effect_size", Exact(comparison, "effectSize") },
                { "comparison_reason", comparisonReason },
                { "budgets", BudgetsVerdict(result) },
                { "processes", processes },
                { "process_median_min_ns", lowest },
                { "process_median_max_ns", highest },
                { "saved_verdict", Exact(against, "verdict") },
                { "saved_ns_per_iteration",
                  Exact(against, "nanosecondsPerIteration") },
                { "saved_relative_change", Exact(against, "relativeChange") },
                { "saved_relative_lower", Exact(against, "relativeLower") },
                { "saved_relative_upper", Exact(against, "relativeUpper") },
                { "saved_p_value", Exact(against, "pValue") },
                { "saved_effect_size", Exact(against, "effectSize") },
                { "saved_reason", Exact(against, "reason") },
            };
        }
    } // namespace

    std::string
    BenchCsv(const JsonValue &document)
    {
        const auto line = [](const auto &fields, bool names) {
            std::string out;
            for (std::size_t index = 0; index < fields.size(); ++index)
            {
                const auto &[name, value] = fields[index];
                out += index == 0 ? "" : ",";
                out += names ? std::string{ name } : CsvField(value);
            }
            return out + "\r\n";
        };
        // The names of the columns come from the same list as their values.
        const JsonValue none;
        std::string text = line(CsvFields({ &none, &none, &none }), true);
        for (const Row &row : Rows(document))
        {
            text += line(CsvFields(row), false);
        }
        return text;
    }
} // namespace Canonique::Catch3::Runner
