// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later

// `--analytics`.

#include <algorithm>
#include <cstdio>
#include <vector>

#include "Json.hpp"
#include "RunnerParts.hpp"

namespace Progmasoft::Catch3::Runner::Cli
{
    using Runner::JsonValue;

    namespace
    {
        std::string
        FormatMicroseconds(std::int64_t microseconds)
        {
            char buffer[32];
            std::snprintf(buffer,
                          sizeof(buffer),
                          "%.3f s",
                          static_cast<double>(microseconds) / 1e6);
            return buffer;
        }
    } // namespace

    /// What the history says about the tests: `--analytics`.
    int
    Analytics(const Runner::Options &options,
              const Runner::History &history,
              const std::filesystem::path &file)
    {
        struct Row
        {
            std::string key;
            double failureRate = 0.0;
            std::size_t runs = 0;
            std::size_t flakyEvents = 0;
            std::int64_t median = 0;
            std::int64_t recentMedian = 0;
            std::int64_t olderMedian = 0;
            std::string quarantine;
        };
        std::vector<Row> rows;
        for (const auto &[key, test] : history.Tests())
        {
            Row row;
            row.key = key;
            std::size_t failures = 0;
            std::vector<std::int64_t> recent;
            std::vector<std::int64_t> older;
            std::size_t position = 0;
            for (auto record = test.records.rbegin();
                 record != test.records.rend();
                 ++record, ++position)
            {
                ++row.runs;
                failures += IsFailure(record->outcome) ? 1 : 0;
                if (record->outcome == Outcome::kPassed)
                {
                    (position < 5 ? recent : older)
                        .push_back(record->durationMicroseconds);
                }
            }
            const auto median = [](std::vector<std::int64_t> values) {
                if (values.empty())
                {
                    return std::int64_t{ 0 };
                }
                std::sort(values.begin(), values.end());
                return values[values.size() / 2];
            };
            row.failureRate = row.runs == 0
                                  ? 0.0
                                  : static_cast<double>(failures)
                                        / static_cast<double>(row.runs);
            row.flakyEvents = test.FlakyEvents(20);
            row.median = test.DurationPercentile(0.5).value_or(0);
            row.recentMedian = median(recent);
            row.olderMedian = median(older);
            if (test.quarantine)
            {
                row.quarantine = test.quarantine->reason;
            }
            rows.push_back(std::move(row));
        }
        const auto top = [&](auto key, std::size_t count) {
            std::vector<const Row *> ordered;
            ordered.reserve(rows.size());
            for (const auto &row : rows)
            {
                ordered.push_back(&row);
            }
            std::stable_sort(ordered.begin(),
                             ordered.end(),
                             [&](const Row *left, const Row *right) {
                                 return key(*left) > key(*right);
                             });
            ordered.resize(std::min(count, ordered.size()));
            return ordered;
        };
        const auto flaky = top(
            [](const Row &row) {
                return static_cast<double>(row.flakyEvents);
            },
            10);
        const auto failing = top(
            [](const Row &row) {
                return row.failureRate;
            },
            10);
        const auto slowest = top(
            [](const Row &row) {
                return static_cast<double>(row.median);
            },
            10);
        const auto slower = top(
            [](const Row &row) {
                return row.olderMedian > 0
                           ? static_cast<double>(row.recentMedian)
                                 / static_cast<double>(row.olderMedian)
                           : 0.0;
            },
            10);

        if (options.analyticsJson)
        {
            JsonValue report = JsonValue::Object();
            report.Set("format", "catch3-analytics");
            report.Set("version", 1);
            report.Set("runs", history.Runs().size());
            report.Set("tests", rows.size());
            JsonValue tests = JsonValue::Array();
            for (const auto &row : rows)
            {
                JsonValue item = JsonValue::Object();
                item.Set("id", row.key);
                item.Set("runs", row.runs);
                item.Set("failureRate", row.failureRate);
                item.Set("flakyEvents", row.flakyEvents);
                item.Set("medianMicroseconds", row.median);
                item.Set("recentMedianMicroseconds", row.recentMedian);
                item.Set("olderMedianMicroseconds", row.olderMedian);
                if (!row.quarantine.empty())
                {
                    item.Set("quarantine", row.quarantine);
                }
                tests.Append(std::move(item));
            }
            report.Set("tests", std::move(tests));
            std::fputs(report.ToPrettyString().c_str(), stdout);
            return 0;
        }
        std::printf("history: %s\n%zu run(s), %zu test(s)\n",
                    file.string().c_str(),
                    history.Runs().size(),
                    rows.size());
        std::printf("\nflaky (last 20 runs):\n");
        for (const Row *row : flaky)
        {
            if (row->flakyEvents > 0)
            {
                std::printf("  %3zu  %s\n",
                            row->flakyEvents,
                            row->key.c_str());
            }
        }
        std::printf("\nin quarantine:\n");
        for (const auto &row : rows)
        {
            if (!row.quarantine.empty())
            {
                std::printf("  %s: %s\n",
                            row.key.c_str(),
                            row.quarantine.c_str());
            }
        }
        std::printf("\nfailing most often:\n");
        for (const Row *row : failing)
        {
            if (row->failureRate > 0.0)
            {
                std::printf("  %3.0f%%  %s\n",
                            row->failureRate * 100.0,
                            row->key.c_str());
            }
        }
        std::printf("\nslowest (median):\n");
        for (const Row *row : slowest)
        {
            std::printf("  %10s  %s\n",
                        FormatMicroseconds(row->median).c_str(),
                        row->key.c_str());
        }
        std::printf(
            "\ngetting slower (last 5 runs against the 15 before):\n");
        for (const Row *row : slower)
        {
            if (row->olderMedian > 0
                && row->recentMedian > row->olderMedian * 3 / 2)
            {
                std::printf("  %10s -> %-10s  %s\n",
                            FormatMicroseconds(row->olderMedian).c_str(),
                            FormatMicroseconds(row->recentMedian).c_str(),
                            row->key.c_str());
            }
        }
        return 0;
    }
} // namespace Progmasoft::Catch3::Runner::Cli
