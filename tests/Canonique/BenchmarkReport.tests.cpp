// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// The four formats, made from results written by hand, so that nothing here
// measures anything.

#include <Canonique/BenchmarkEngine.hpp>
#include <Canonique/Runner/BenchmarkReport.hpp>
#include <Progmasoft/Catch3/Matchers/String.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <Progmasoft/Runner/Json.hpp>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace
{
    namespace Bench = Canonique::Catch3;
    namespace Reports = Canonique::Catch3::Runner;
    using Catch::Matchers::ContainsSubstring;
    using Progmasoft::Catch3::Runner::JsonValue;
    using Progmasoft::Catch3::Runner::ParseJson;

    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
    constexpr double kInfinity = std::numeric_limits<double>::infinity();

    /// A result whose time is known: numbers that need every digit.
    Bench::BenchResult
    Measured(std::string name)
    {
        Bench::BenchResult result;
        result.name = std::move(name);
        result.iterations = 1000;
        result.totalIterations = 20000;
        result.samples = { 12.5, 12.5 };
        result.summary.median = 12.5;
        result.summary.mean = 1.0 / 3.0;
        result.nanosecondsPerIteration = 12.5;
        result.interval.lower = 12.25;
        result.interval.upper = 13.0;
        result.iterationsPerSecond = 80000000.0;
        result.allocationsReason = "allocations were not tracked";
        for (auto &counter : result.counters)
        {
            counter.reason = "permission denied";
        }
        result.counters[1].perIteration = 41.5;
        result.comparisonReason = "the benchmark is in no group";
        return result;
    }

    /// A result whose time means nothing, with values that are not numbers.
    Bench::BenchResult
    Unknown(std::string name)
    {
        Bench::BenchResult result = Measured(std::move(name));
        result.timeStatus = Bench::BenchTimeStatus::kWithinOverhead;
        result.nanosecondsPerIteration.reset();
        result.iterationsPerSecond.reset();
        result.throughputReason = "no time";
        result.interval.lower = kNaN;
        result.interval.upper = kInfinity;
        result.summary.mean = kInfinity;
        result.instructionsPerCycle = kNaN;
        result.scalingEfficiency = kInfinity;
        return result;
    }

    Bench::BenchReport
    Report(std::string name, std::vector<Bench::BenchResult> results)
    {
        Bench::BenchReport report;
        report.name = std::move(name);
        report.seed = std::numeric_limits<std::uint64_t>::max();
        Bench::BenchCell cell;
        cell.epochs = 2;
        cell.results = std::move(results);
        report.cells.push_back(std::move(cell));
        return report;
    }

    JsonValue
    Document(const Bench::BenchReport &report, const std::string &test)
    {
        JsonValue entry = Canonique::Catch3::Detail::BenchEntryJson(report);
        entry.Set("test", Reports::ValidUtf8(test));
        std::vector<JsonValue> entries;
        entries.push_back(std::move(entry));
        return Reports::BenchDocument("tests", std::move(entries));
    }

    /// The records of RFC 4180, each a list of fields.
    std::vector<std::vector<std::string>>
    ReadCsv(const std::string &text)
    {
        std::vector<std::vector<std::string>> records(1);
        std::string field;
        bool quoted = false;
        for (std::size_t at = 0; at < text.size(); ++at)
        {
            const char character = text[at];
            if (quoted)
            {
                if (character != '"')
                {
                    field += character;
                }
                else if (at + 1 < text.size() && text[at + 1] == '"')
                {
                    field += '"';
                    ++at;
                }
                else
                {
                    quoted = false;
                }
            }
            else if (character == '"')
            {
                quoted = true;
            }
            else if (character == ',')
            {
                records.back().push_back(std::exchange(field, {}));
            }
            else if (character == '\r' && at + 1 < text.size()
                     && text[at + 1] == '\n')
            {
                records.back().push_back(std::exchange(field, {}));
                records.emplace_back();
                ++at;
            }
            else
            {
                field += character;
            }
        }
        records.pop_back();
        return records;
    }

    /// The field of record `row` under the column `name`.
    std::string
    Field(const std::vector<std::vector<std::string>> &records,
          std::size_t row,
          const std::string &name)
    {
        for (std::size_t column = 0; column < records.front().size(); ++column)
        {
            if (records.front()[column] == name)
            {
                return records.at(row).at(column);
            }
        }
        FAIL("no column " << name);
        return {};
    }

    class CommaDecimals final: public std::numpunct<char>
    {
        char
        do_decimal_point() const override
        {
            return ',';
        }

        char
        do_thousands_sep() const override
        {
            return '.';
        }

        std::string
        do_grouping() const override
        {
            return "\3";
        }
    };

    constexpr const char *kAwkward = "a \"b\", c|d\ne\x01\xff";
} // namespace

TEST_CASE("Only well-formed UTF-8 leaves a benchmark report",
          "[canonique][benchmark][report]")
{
    const auto replaced = [](int count) {
        std::string text;
        for (int index = 0; index < count; ++index)
        {
            text += "\xEF\xBF\xBD";
        }
        return text;
    };
    CHECK(Reports::ValidUtf8("plain \xC3\xA9 \xE2\x82\xAC \xF0\x9F\x90\xA6")
          == "plain \xC3\xA9 \xE2\x82\xAC \xF0\x9F\x90\xA6");
    CHECK(Reports::ValidUtf8("\xff") == replaced(1));
    // Overlong, a surrogate, beyond U+10FFFF and cut short.
    CHECK(Reports::ValidUtf8("\xC0\xAF") == replaced(2));
    CHECK(Reports::ValidUtf8("\xED\xA0\x80") == replaced(3));
    CHECK(Reports::ValidUtf8("\xF4\x90\x80\x80") == replaced(4));
    CHECK(Reports::ValidUtf8("\xE2\x82") == replaced(2));
}

TEST_CASE("The JSON report leaves out what is not known and says why",
          "[canonique][benchmark][report]")
{
    const JsonValue document
        = Document(Report(kAwkward, { Measured("known"), Unknown("unknown") }),
                   kAwkward);
    const std::string text = document.ToPrettyString();
    CHECK_THAT(text, !ContainsSubstring("null"));
    CHECK_THAT(text, !ContainsSubstring("NaN"));
    CHECK_THAT(text, !ContainsSubstring("Infinity"));

    const auto read = ParseJson(text);
    REQUIRE(read);
    CHECK((*read)["format"].AsString() == "catch3-bench");
    CHECK((*read)["version"].AsNumber() == 1);
    const JsonValue &entry = (*read)["benchmarks"].Items().at(0);
    CHECK(entry["name"].AsString() == "a \"b\", c|d\ne\x01\xEF\xBF\xBD");
    CHECK(entry["seed"].AsString() == "18446744073709551615");
    const auto &results = entry["cells"].Items().at(0)["results"].Items();

    const JsonValue &known = results.at(0);
    CHECK(known["nanosecondsPerIteration"].AsNumber() == 12.5);
    CHECK(known["summary"]["mean"].AsNumber() == 1.0 / 3.0);
    CHECK(known["interval"]["upper"].AsNumber() == 13.0);
    CHECK(known["counters"].Items().at(0)["perIteration"].IsNull());
    CHECK(known["counters"].Items().at(0)["reason"].AsString()
          == "permission denied");
    CHECK(known["counters"].Items().at(1)["perIteration"].AsNumber() == 41.5);

    const JsonValue &unknown = results.at(1);
    for (const char *absent : { "nanosecondsPerIteration",
                                "interval",
                                "summary",
                                "iterationsPerSecond",
                                "instructionsPerCycle",
                                "scalingEfficiency" })
    {
        CAPTURE(absent);
        CHECK(unknown[absent].IsNull());
    }
    CHECK(unknown["timeStatus"].AsString() == "within-overhead");
    CHECK_THAT(unknown["timeReason"].AsString(),
               ContainsSubstring("empty loop"));
    CHECK(unknown["throughputReason"].AsString() == "no time");
}

TEST_CASE("A benchmark report as a Markdown table",
          "[canonique][benchmark][report]")
{
    Bench::BenchReport report
        = Report("a|b", { Measured("a|b"), Unknown("two\nlines_<x>") });
    report.environment.push_back({ Bench::EnvironmentCheck::kTurbo,
                                   Bench::EnvironmentVerdict::kWarning,
                                   "turbo is on" });
    report.environment.push_back({ Bench::EnvironmentCheck::kSanitizer,
                                   Bench::EnvironmentVerdict::kOk,
                                   "no sanitizer" });

    const std::string markdown
        = Reports::BenchMarkdown(Document(report, "a|b"),
                                 Bench::BenchCounterMode::kAuto);
    CHECK(markdown
          == "| Benchmark | Time/op | 95% CI | Ops/s | Cycles/op |\n"
             "| --- | ---: | ---: | ---: | ---: |\n"
             "| a\\|b | 12.5 ns | 12.2 ns .. 13.0 ns | 80.0M | 41.5 |\n"
             "| a\\|b / two\\\\nlines\\_&lt;x> | n/a (1) | n/a (1) | n/a (2) "
             "| 41.5 |\n"
             "\n"
             "- (1) the work cannot be told apart from the empty loop; is it "
             "optimized away?\n"
             "- (2) no time\n"
             "\n"
             "The environment disturbs measurements:\n"
             "\n"
             "- turbo: turbo is on\n");
}

TEST_CASE("The counter mode chooses the columns of the readable formats",
          "[canonique][benchmark][report]")
{
    const JsonValue document
        = Document(Report("one", { Measured("one") }), "one");

    const std::string all
        = Reports::BenchTable(document, Bench::BenchCounterMode::kAll);
    CHECK_THAT(all, ContainsSubstring("Cycles/op"));
    CHECK_THAT(all, ContainsSubstring("Page faults/op"));
    CHECK_THAT(all, ContainsSubstring("page faults: permission denied"));

    const std::string automatic
        = Reports::BenchTable(document, Bench::BenchCounterMode::kAuto);
    CHECK_THAT(automatic, ContainsSubstring("Cycles/op"));
    CHECK_THAT(automatic, !ContainsSubstring("Page faults/op"));

    const std::string none
        = Reports::BenchTable(document, Bench::BenchCounterMode::kNone);
    CHECK_THAT(none, !ContainsSubstring("Cycles/op"));
    CHECK_THAT(none, ContainsSubstring("12.5 ns"));
}

TEST_CASE("A comparison, allocations and a budget in the table",
          "[canonique][benchmark][report]")
{
    Bench::BenchResult base = Measured("base");
    base.baseline = true;
    base.allocations = Bench::BenchAllocations{};
    base.allocations->allocationsPerIteration = 2.0;

    Bench::BenchResult other = Measured("other");
    other.comparisonReason.clear();
    other.comparison = Bench::SampleComparison{};
    other.comparison->status = Bench::StatisticStatus::kOk;
    other.comparison->verdict = Bench::ComparisonVerdict::kSlower;
    other.comparison->shift.relativeShift = 0.125;
    Bench::BenchBudgetResult budget;
    budget.budget.kind = Bench::BenchBudgetKind::kMaximumLatency;
    budget.budget.limit = 10.0;
    budget.status = Bench::BenchBudgetStatus::kFailed;
    budget.actual = 12.5;
    other.budgets.push_back(budget);

    const JsonValue document
        = Document(Report("group", { base, other }), "group");
    const std::string table
        = Reports::BenchTable(document, Bench::BenchCounterMode::kNone);
    CHECK_THAT(table, ContainsSubstring("vs baseline"));
    CHECK_THAT(table, ContainsSubstring("slower (+12.5%)"));
    CHECK_THAT(table, ContainsSubstring("Allocs/op"));
    CHECK_THAT(table, ContainsSubstring("2.00"));
    CHECK_THAT(table, ContainsSubstring("max-latency failed"));

    const auto records = ReadCsv(Reports::BenchCsv(document));
    REQUIRE(records.size() == 3);
    CHECK(Field(records, 1, "baseline") == "true");
    CHECK(Field(records, 1, "allocations_per_iteration") == "2");
    CHECK(Field(records, 1, "budgets").empty());
    CHECK(Field(records, 2, "verdict") == "slower");
    CHECK(Field(records, 2, "relative_change") == "0.125");
    CHECK(Field(records, 2, "allocations_reason")
          == "allocations were not tracked");
    CHECK(Field(records, 2, "budgets") == "failed");
}

TEST_CASE("The CSV report quotes names and keeps every digit",
          "[canonique][benchmark][report]")
{
    const auto records = ReadCsv(Reports::BenchCsv(
        Document(Report(kAwkward, { Measured(" padded "), Unknown(kAwkward) }),
                 "test,\r\nname")));
    REQUIRE(records.size() == 3);
    for (const auto &record : records)
    {
        CHECK(record.size() == records.front().size());
    }
    CHECK(Field(records, 1, "test") == "test,\r\nname");
    CHECK(Field(records, 1, "candidate") == " padded ");
    // RFC 4180 has no place for U+0001; the byte 0xff is no UTF-8.
    CHECK(Field(records, 2, "candidate")
          == "a \"b\", c|d\ne\xEF\xBF\xBD\xEF\xBF\xBD");
    CHECK(Field(records, 1, "ns_per_iteration") == "12.5");
    CHECK(Field(records, 1, "interval_upper_ns") == "13");
    CHECK(Field(records, 1, "cycles") == "41.5");
    CHECK(Field(records, 1, "instructions").empty());
    CHECK_THAT(Field(records, 1, "counters_reason"),
               ContainsSubstring("instructions: permission denied"));
    CHECK(Field(records, 2, "ns_per_iteration").empty());
    CHECK(Field(records, 2, "interval_lower_ns").empty());
    CHECK(Field(records, 2, "iterations_per_second").empty());
    CHECK(Field(records, 2, "time_status") == "within-overhead");
    CHECK_THAT(Field(records, 2, "time_reason"),
               ContainsSubstring("empty loop"));
}

TEST_CASE("Benchmark reports do not follow the locale",
          "[canonique][benchmark][report]")
{
    const auto formats = [] {
        Bench::BenchResult result = Measured("grouped");
        result.iterations = 1234567;
        result.nanosecondsPerIteration = 1234567.5;
        const JsonValue document
            = Document(Report("grouped", { result }), "grouped");
        return document.ToString() + Reports::BenchCsv(document)
               + Reports::BenchMarkdown(document,
                                        Bench::BenchCounterMode::kAuto)
               + Reports::BenchTable(document, Bench::BenchCounterMode::kAll);
    };
    const std::string classic = formats();
    const std::locale previous = std::locale::global(
        std::locale(std::locale::classic(), new CommaDecimals));
    const std::string other = formats();
    std::locale::global(previous);
    CHECK(other == classic);
    CHECK_THAT(classic, ContainsSubstring("1234567.5"));
    CHECK_THAT(classic, ContainsSubstring("1.23 ms"));
}

TEST_CASE("A report of nothing is a whole document in every format",
          "[canonique][benchmark][report]")
{
    const JsonValue document = Reports::BenchDocument("tests", {});
    CHECK(document["benchmarks"].Items().empty());
    CHECK(Reports::BenchMarkdown(document, Bench::BenchCounterMode::kAuto)
          == "No benchmark results.\n");
    const auto records = ReadCsv(Reports::BenchCsv(document));
    REQUIRE(records.size() == 1);
    CHECK(records.front().front() == "test");
    CHECK(records.front().back() == "saved_reason");
}
