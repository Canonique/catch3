// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// The console and Markdown forms of a catch3-bench document. Both round for
// a reader and say below the table why a value is missing.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <locale>
#include <sstream>
#include <utility>

#include "BenchmarkReport.hpp"
#include "BenchmarkRows.hpp"

namespace Canonique::Catch3::Runner
{
    namespace
    {
        template<typename Wanted>
        bool
        AnyResult(const std::vector<Row> &rows, Wanted wanted)
        {
            return std::any_of(rows.begin(), rows.end(), [&](const Row &row) {
                return wanted(*row.result);
            });
        }

        /// `value` as the classic locale writes it, whatever the program's is.
        std::string
        Number(double value, int precision, bool fixed)
        {
            std::ostringstream text;
            text.imbue(std::locale::classic());
            if (fixed)
            {
                text << std::fixed;
            }
            text << std::setprecision(precision) << value;
            return text.str();
        }

        /// About three digits.
        std::string
        Rounded(double value)
        {
            const double size = std::abs(value);
            if (size >= 100.0)
            {
                return Number(value, 0, true);
            }
            if (size >= 10.0)
            {
                return Number(value, 1, true);
            }
            if (size >= 1.0)
            {
                return Number(value, 2, true);
            }
            return Number(value, 3, false);
        }

        std::string
        Duration(double nanoseconds)
        {
            constexpr std::array<const char *, 4> units{ "ns",
                                                         "us",
                                                         "ms",
                                                         "s" };
            std::size_t unit = 0;
            while (unit + 1 < units.size() && std::abs(nanoseconds) >= 999.5)
            {
                nanoseconds /= 1000.0;
                ++unit;
            }
            return Rounded(nanoseconds) + " " + units[unit];
        }

        std::string
        Quantity(double value)
        {
            constexpr std::array<const char *, 5> units{ "",
                                                         "k",
                                                         "M",
                                                         "G",
                                                         "T" };
            std::size_t unit = 0;
            while (unit + 1 < units.size() && std::abs(value) >= 999.5)
            {
                value /= 1000.0;
                ++unit;
            }
            return Rounded(value) + units[unit];
        }

        std::string
        SignedPercent(double share)
        {
            return (share > 0.0 ? "+" : "") + Rounded(share * 100.0) + "%";
        }

        struct Column final
        {
            std::string header;
            bool number = true;
            std::vector<std::string> cells;
        };

        /// The table both readable formats show.
        struct Table final
        {
            std::vector<Column> columns;
            std::vector<std::string> notes;
            std::vector<std::string> warnings;
            /// About the run as a whole.
            std::vector<std::string> remarks;

            /// What a cell without a value shows: a mark that leads to the
            /// reason below the table.
            std::string
            Missing(const std::string &reason)
            {
                if (reason.empty())
                {
                    return "-";
                }
                auto found = std::find(notes.begin(), notes.end(), reason);
                if (found == notes.end())
                {
                    notes.push_back(reason);
                    found = notes.end() - 1;
                }
                return "n/a (" + std::to_string(found - notes.begin() + 1)
                       + ")";
            }

            template<typename Show>
            void
            Add(std::string header,
                const std::vector<Row> &rows,
                Show show,
                bool number = true)
            {
                Column column;
                column.header = std::move(header);
                column.number = number;
                column.cells.reserve(rows.size());
                for (const Row &row : rows)
                {
                    column.cells.push_back(show(row));
                }
                columns.push_back(std::move(column));
            }
        };

        std::string
        Label(const Row &row)
        {
            const std::string &test = (*row.entry)["test"].AsString();
            const std::string &name = (*row.entry)["name"].AsString();
            const std::string &candidate = (*row.result)["name"].AsString();
            std::string label
                = test == name || test.empty() ? name : test + " / " + name;
            if (candidate != name)
            {
                label += " / " + candidate;
            }
            return label;
        }

        /// The type, the parameters and the threads of a cell.
        std::string
        CaseText(const JsonValue &cell)
        {
            std::string text = cell["type"].AsString();
            for (const auto &argument : cell["arguments"].Items())
            {
                text += text.empty() ? "" : ", ";
                text += argument.ToString();
            }
            if (Has(cell, "threads"))
            {
                text += text.empty() ? "" : ", ";
                text += cell["threads"].ToString() + " threads";
            }
            return text;
        }

        std::string
        TimeText(Table &table, const Row &row)
        {
            const JsonValue &result = *row.result;
            if (!Has(result, "nanosecondsPerIteration"))
            {
                return table.Missing(result["timeReason"].AsString());
            }
            return Duration(result["nanosecondsPerIteration"].AsNumber());
        }

        std::string
        IntervalText(Table &table, const Row &row)
        {
            const JsonValue &result = *row.result;
            const JsonValue &interval = result["interval"];
            if (interval.IsNull())
            {
                return table.Missing(Has(result, "timeReason")
                                         ? result["timeReason"].AsString()
                                         : result["intervalReason"].AsString());
            }
            return Duration(interval["lower"].AsNumber()) + " .. "
                   + Duration(interval["upper"].AsNumber());
        }

        /// The verdict of a comparison, or a mark that leads to why there is
        /// none.
        std::string
        VerdictText(Table &table,
                    const JsonValue &comparison,
                    const std::string &missing)
        {
            if (!Has(comparison, "verdict"))
            {
                return table.Missing(missing);
            }
            std::string text = comparison["verdict"].AsString();
            if (Has(comparison, "relativeChange"))
            {
                text += " ("
                        + SignedPercent(comparison["relativeChange"].AsNumber())
                        + ")";
            }
            if (Has(comparison, "reason"))
            {
                text += ", " + comparison["reason"].AsString();
            }
            return text;
        }

        std::string
        ComparisonText(Table &table, const Row &row)
        {
            const JsonValue &result = *row.result;
            if (result["baseline"].AsBoolean())
            {
                return "baseline";
            }
            return VerdictText(table,
                               result["comparison"],
                               result["comparisonReason"].AsString());
        }

        /// The lowest and highest of the processes' medians, and how many
        /// processes there were: what the pooled time hides.
        std::string
        ProcessText(Table &table, const Row &row)
        {
            const JsonValue &result = *row.result;
            double lowest = 0.0;
            double highest = 0.0;
            bool first = true;
            for (const auto &median : result["processMedians"].Items())
            {
                const double value = median.AsNumber();
                lowest = first ? value : std::min(lowest, value);
                highest = first ? value : std::max(highest, value);
                first = false;
            }
            if (first || !Has(result, "nanosecondsPerIteration"))
            {
                return table.Missing(result["timeReason"].AsString());
            }
            return Duration(lowest) + " - " + Duration(highest) + " ("
                   + result["processes"].ToString() + ")";
        }

        std::string
        BudgetText(const Row &row)
        {
            std::string text;
            for (const auto &budget : (*row.result)["budgets"].Items())
            {
                text += text.empty() ? "" : "; ";
                text += budget["kind"].AsString() + " "
                        + budget["status"].AsString();
                if (Has(budget, "reason"))
                {
                    text += " (" + budget["reason"].AsString() + ")";
                }
            }
            return text.empty() ? "-" : text;
        }

        /// A counter's name in the document and its column in the tables.
        struct CounterColumn final
        {
            const char *name;
            const char *header;
            /// Whether it counts nanoseconds.
            bool time;
        };

        constexpr std::array<CounterColumn, 8> kCounterColumns{ {
            { "cpu time", "CPU time/op", true },
            { "cycles", "Cycles/op", false },
            { "instructions", "Instructions/op", false },
            { "branches", "Branches/op", false },
            { "branch misses", "Branch misses/op", false },
            { "cache misses", "Cache misses/op", false },
            { "page faults", "Page faults/op", false },
            { "context switches", "Switches/op", false },
        } };

        void
        AddCounters(Table &table,
                    const std::vector<Row> &rows,
                    BenchCounterMode mode)
        {
            if (mode == BenchCounterMode::kNone)
            {
                return;
            }
            for (const CounterColumn &column : kCounterColumns)
            {
                if (mode == BenchCounterMode::kAuto
                    && !AnyResult(rows, [&](const JsonValue &result) {
                           return Has(Counted(result, column.name),
                                      "perIteration");
                       }))
                {
                    continue;
                }
                table.Add(column.header, rows, [&](const Row &row) {
                    const JsonValue &counter
                        = Counted(*row.result, column.name);
                    if (!Has(counter, "perIteration"))
                    {
                        return table.Missing(std::string{ column.name } + ": "
                                             + counter["reason"].AsString());
                    }
                    const double value = counter["perIteration"].AsNumber();
                    return column.time ? Duration(value) : Quantity(value);
                });
            }
            if (AnyResult(rows, [](const JsonValue &result) {
                    return Has(result, "instructionsPerCycle");
                }))
            {
                table.Add("IPC", rows, [](const Row &row) {
                    const JsonValue &result = *row.result;
                    return Has(result, "instructionsPerCycle")
                               ? Rounded(
                                     result["instructionsPerCycle"].AsNumber())
                               : std::string{ "-" };
                });
            }
        }

        void
        AddWarnings(Table &table, const JsonValue &document)
        {
            for (const auto &entry : document["benchmarks"].Items())
            {
                for (const auto &finding : entry["environment"].Items())
                {
                    if (finding["verdict"].AsString() != "warning")
                    {
                        continue;
                    }
                    std::string warning = finding["check"].AsString() + ": "
                                          + finding["detail"].AsString();
                    if (std::find(table.warnings.begin(),
                                  table.warnings.end(),
                                  warning)
                        == table.warnings.end())
                    {
                        table.warnings.push_back(std::move(warning));
                    }
                }
            }
        }

        void
        AddThroughput(Table &table,
                      const std::vector<Row> &rows,
                      const char *header,
                      const char *key)
        {
            table.Add(header, rows, [&](const Row &row) {
                const JsonValue &result = *row.result;
                return Has(result, key)
                           ? Quantity(result[key].AsNumber())
                           : table.Missing(
                                 result["throughputReason"].AsString());
            });
        }

        /// What was compared with, and what a column cannot say.
        void
        AddBaselineRemarks(Table &table, const JsonValue &run)
        {
            std::string text = "compared with the baseline '"
                               + run["source"].AsString() + "'";
            if (Has(run, "commit"))
            {
                text += " of commit " + run["commit"].AsString().substr(0, 12);
            }
            text += ": " + run["compared"].ToString() + " result(s), "
                    + std::to_string(run["regressions"].Items().size())
                    + " slower";
            table.remarks.push_back(std::move(text));
            std::vector<std::string> missing;
            for (const auto &name : run["onlyBaseline"].Items())
            {
                missing.push_back(name.AsString());
            }
            if (!missing.empty())
            {
                table.remarks.push_back("only in the baseline: "
                                        + Listed(missing));
            }
            for (const auto &warning : run["warnings"].Items())
            {
                table.remarks.push_back("warning: " + warning.AsString());
            }
        }

        Table
        MakeTable(const JsonValue &document, BenchCounterMode mode)
        {
            const std::vector<Row> rows = Rows(document);
            Table table;
            table.Add("Benchmark", rows, Label, false);
            if (std::any_of(rows.begin(), rows.end(), [](const Row &row) {
                    return !CaseText(*row.cell).empty();
                }))
            {
                table.Add(
                    "Case",
                    rows,
                    [](const Row &row) {
                        const std::string text = CaseText(*row.cell);
                        return text.empty() ? std::string{ "-" } : text;
                    },
                    false);
            }
            table.Add("Time/op", rows, [&](const Row &row) {
                return TimeText(table, row);
            });
            std::string interval = "CI";
            if (!rows.empty())
            {
                const double confidence
                    = (*rows.front().entry)["confidence"].AsNumber();
                if (std::all_of(rows.begin(), rows.end(), [&](const Row &row) {
                        const double other
                            = (*row.entry)["confidence"].AsNumber();
                        return !(other < confidence) && !(other > confidence);
                    }))
                {
                    interval = Number(confidence * 100.0, 6, false) + "% CI";
                }
            }
            table.Add(interval, rows, [&](const Row &row) {
                return IntervalText(table, row);
            });
            if (AnyResult(rows, [](const JsonValue &result) {
                    return result["processes"].AsUnsigned() > 1U;
                }))
            {
                table.Add("Process medians", rows, [&](const Row &row) {
                    return ProcessText(table, row);
                });
                table.remarks.emplace_back(
                    "each time is over the samples of several processes, and "
                    "its interval counts how the processes differ");
            }
            AddThroughput(table, rows, "Ops/s", "iterationsPerSecond");
            if (AnyResult(rows, [](const JsonValue &result) {
                    return Has(result, "bytesPerSecond");
                }))
            {
                AddThroughput(table, rows, "Bytes/s", "bytesPerSecond");
            }
            if (AnyResult(rows, [](const JsonValue &result) {
                    return Has(result, "itemsPerSecond");
                }))
            {
                AddThroughput(table, rows, "Items/s", "itemsPerSecond");
            }
            if (AnyResult(rows, [](const JsonValue &result) {
                    return Has(result, "comparison")
                           || result["baseline"].AsBoolean();
                }))
            {
                table.Add(
                    "vs baseline",
                    rows,
                    [&](const Row &row) {
                        return ComparisonText(table, row);
                    },
                    false);
            }
            if (Has(document, "baselineRun"))
            {
                table.Add(
                    "vs saved run",
                    rows,
                    [&](const Row &row) {
                        const JsonValue &against = (*row.result)["baselineRun"];
                        return VerdictText(table,
                                           against,
                                           against["reason"].AsString());
                    },
                    false);
                AddBaselineRemarks(table, document["baselineRun"]);
            }
            const auto tracked = [](const JsonValue &result) {
                return Has(result, "allocations")
                       || (Has(result, "allocationsReason")
                           && result["allocationsReason"].AsString()
                                  != "allocations were not tracked");
            };
            if (AnyResult(rows, tracked))
            {
                table.Add("Allocs/op", rows, [&](const Row &row) {
                    const JsonValue &result = *row.result;
                    const JsonValue &allocations = result["allocations"];
                    if (!allocations.IsNull())
                    {
                        return Rounded(allocations["perIteration"].AsNumber());
                    }
                    return table.Missing(
                        tracked(result) ? result["allocationsReason"].AsString()
                                        : std::string{});
                });
            }
            AddCounters(table, rows, mode);
            if (AnyResult(rows, [](const JsonValue &result) {
                    return Has(result, "scalingEfficiency");
                }))
            {
                table.Add("Scaling", rows, [&](const Row &row) {
                    const JsonValue &result = *row.result;
                    return Has(result, "scalingEfficiency")
                               ? Rounded(result["scalingEfficiency"].AsNumber()
                                         * 100.0)
                                     + "%"
                               : table.Missing(
                                     result["scalingReason"].AsString());
                });
            }
            if (AnyResult(rows, [](const JsonValue &result) {
                    return !result["budgets"].Items().empty();
                }))
            {
                table.Add("Budgets", rows, BudgetText, false);
            }
            for (Column &column : table.columns)
            {
                for (std::string &cell : column.cells)
                {
                    cell = Visible(cell);
                }
            }
            AddWarnings(table, document);
            return table;
        }

        /// The characters of UTF-8 text, which is what aligns on a terminal
        /// for most scripts.
        std::size_t
        Width(std::string_view text) noexcept
        {
            return static_cast<std::size_t>(
                std::count_if(text.begin(), text.end(), [](char character) {
                    return (static_cast<unsigned char>(character) & 0xC0U)
                           != 0x80U;
                }));
        }

        std::string
        MarkdownText(std::string_view text)
        {
            std::string escaped;
            for (const char character : text)
            {
                if (character == '<')
                {
                    escaped += "&lt;";
                    continue;
                }
                if (character == '&')
                {
                    escaped += "&amp;";
                    continue;
                }
                if (std::string_view{ "\\`*_[]~|" }.find(character)
                    != std::string_view::npos)
                {
                    escaped += '\\';
                }
                escaped += character;
            }
            return escaped;
        }

    } // namespace

    std::string
    BenchRegressionLine(std::string_view label,
                        std::string_view source,
                        double nanoseconds,
                        const JsonValue &against)
    {
        const auto share = [&against](std::string_view key) {
            return SignedPercent(against[key].AsNumber());
        };
        return std::string{ label } + ": " + Duration(nanoseconds) + " against "
               + Duration(against["nanosecondsPerIteration"].AsNumber())
               + " in the baseline '" + std::string{ source } + "' ("
               + share("relativeChange") + ", interval "
               + share("relativeLower") + " to " + share("relativeUpper") + ")";
    }

    std::string
    BenchTable(const JsonValue &document, BenchCounterMode counters)
    {
        const Table table = MakeTable(document, counters);
        const std::size_t rows = table.columns.front().cells.size();
        if (rows == 0)
        {
            return "No benchmark results.\n";
        }
        std::vector<std::size_t> widths;
        for (const Column &column : table.columns)
        {
            std::size_t width = Width(column.header);
            for (const std::string &cell : column.cells)
            {
                width = std::max(width, Width(cell));
            }
            widths.push_back(width);
        }
        std::string text = "\nbenchmarks:\n";
        const auto line = [&](auto cellOf) {
            std::string out = " ";
            for (std::size_t index = 0; index < widths.size(); ++index)
            {
                const Column &column = table.columns[index];
                const std::string &cell = cellOf(column);
                const std::string padding(widths[index] - Width(cell), ' ');
                out += ' ';
                out += column.number ? padding + cell : cell + padding;
                out += ' ';
            }
            out.erase(out.find_last_not_of(' ') + 1);
            text += out + "\n";
        };
        line([](const Column &column) -> const std::string & {
            return column.header;
        });
        for (std::size_t row = 0; row < rows; ++row)
        {
            line([row](const Column &column) -> const std::string & {
                return column.cells[row];
            });
        }
        for (std::size_t index = 0; index < table.notes.size(); ++index)
        {
            text += "  (" + std::to_string(index + 1) + ") "
                    + Visible(table.notes[index]) + "\n";
        }
        for (const std::string &remark : table.remarks)
        {
            text += "  " + Visible(remark) + "\n";
        }
        for (const std::string &warning : table.warnings)
        {
            text += "  environment: " + Visible(warning) + "\n";
        }
        return text;
    }

    std::string
    BenchMarkdown(const JsonValue &document, BenchCounterMode counters)
    {
        const Table table = MakeTable(document, counters);
        const std::size_t rows = table.columns.front().cells.size();
        if (rows == 0)
        {
            return "No benchmark results.\n";
        }
        std::string text = "|";
        for (const Column &column : table.columns)
        {
            text += " " + MarkdownText(column.header) + " |";
        }
        text += "\n|";
        for (const Column &column : table.columns)
        {
            text += column.number ? " ---: |" : " --- |";
        }
        text += '\n';
        for (std::size_t row = 0; row < rows; ++row)
        {
            text += '|';
            for (const Column &column : table.columns)
            {
                text += " " + MarkdownText(column.cells[row]) + " |";
            }
            text += '\n';
        }
        if (!table.notes.empty())
        {
            text += '\n';
        }
        for (std::size_t index = 0; index < table.notes.size(); ++index)
        {
            text += "- (" + std::to_string(index + 1) + ") "
                    + MarkdownText(Visible(table.notes[index])) + "\n";
        }
        if (!table.remarks.empty())
        {
            text += '\n';
        }
        for (const std::string &remark : table.remarks)
        {
            text += "- " + MarkdownText(Visible(remark)) + "\n";
        }
        if (!table.warnings.empty())
        {
            text += "\nThe environment disturbs measurements:\n\n";
        }
        for (const std::string &warning : table.warnings)
        {
            text += "- " + MarkdownText(Visible(warning)) + "\n";
        }
        return text;
    }
} // namespace Canonique::Catch3::Runner
