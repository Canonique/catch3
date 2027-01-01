// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// Baselines: their names and files, reading them without trusting them, and
// what a run is against one. Nothing here measures real time.

#include <Canonique/BenchmarkEngine.hpp>
#include <Canonique/Catch3/Benchmark.hpp>
#include <Canonique/Runner/BenchmarkBaseline.hpp>
#include <Canonique/Runner/BenchmarkReport.hpp>
#include <Progmasoft/Catch3/Matchers/String.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <Progmasoft/Runner/Json.hpp>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "../Progmasoft/RunnerFixtureClient.hpp"
#include "BenchmarkFakes.hpp"

namespace
{
    namespace Bench = Canonique::Catch3;
    namespace Reports = Canonique::Catch3::Runner;
    namespace Detail = Canonique::Catch3::Detail;
    using BenchmarkFakes::FakeSystem;
    using BenchmarkFakes::ManualClock;
    using Catch::Matchers::ContainsSubstring;
    using Progmasoft::Catch3::Runner::JsonValue;
    using Progmasoft::Catch3::Runner::ParseJson;

    /// Work of about `nanoseconds`, a little different from one sample of
    /// four iterations to the next.
    auto
    About(std::int64_t nanoseconds)
    {
        return [nanoseconds, calls = std::int64_t{ 0 }]() mutable {
            ManualClock::Advance(nanoseconds + (calls++ / 4) % 3);
        };
    }

    /// The entry of a benchmark `name` of the test "speed".
    JsonValue
    Entry(const std::string &name, std::int64_t nanoseconds)
    {
        FakeSystem system;
        const auto report = Bench::Bench(name, system)
                                .epochs(12)
                                .iterations(4)
                                .run(About(nanoseconds));
        JsonValue entry = JsonValue::Object();
        entry.Set("test", "speed");
        const JsonValue benchmark = Detail::BenchEntryJson(report);
        for (const auto &[key, value] : benchmark.Members())
        {
            entry.Set(key, value);
        }
        return entry;
    }

    /// A document of this machine.
    JsonValue
    Document(std::vector<JsonValue> entries)
    {
        JsonValue document
            = Reports::BenchDocument("binary", std::move(entries));
        document.Set("platform", Detail::BenchPlatformJson());
        return document;
    }

    Reports::BenchMeasurements
    Measurements(const JsonValue &document)
    {
        auto read = Reports::ReadBenchMeasurements(document);
        INFO((read ? std::string{} : read.GetError().Message()));
        REQUIRE(read);
        return std::move(*read);
    }

    const JsonValue &
    Against(const JsonValue &document, std::size_t entry = 0)
    {
        return document["benchmarks"]
            .Items()[entry]["cells"]
            .Items()[0]["results"]
            .Items()[0]["baselineRun"];
    }

    /// A report with one result, whose members after "name" are `result`.
    std::string
    Text(const std::string &result, const std::string &cell = R"("arguments":[])")
    {
        return R"({"format":"catch3-bench","version":1,"benchmarks":[)"
               R"({"test":"t","name":"n","cells":[{)"
               + cell + R"(,"results":[{"name":"n",)" + result + "}]}]}]}";
    }

    std::string
    ReadError(const std::string &text)
    {
        const auto document = ParseJson(text);
        REQUIRE(document);
        const auto read = Reports::ReadBenchMeasurements(*document);
        INFO(text);
        REQUIRE_FALSE(read);
        return read.GetError().Message();
    }

    std::string
    LoadError(const std::filesystem::path &file)
    {
        const auto read = Reports::LoadBenchBaseline(file);
        REQUIRE_FALSE(read);
        return read.GetError().Message();
    }

    std::vector<std::string>
    Strings(const JsonValue &list)
    {
        std::vector<std::string> strings;
        for (const auto &item : list.Items())
        {
            strings.push_back(item.AsString());
        }
        return strings;
    }
} // namespace

TEST_CASE("The name of a baseline is safe in a file name on every system",
          "[canonique][benchmark][baseline]")
{
    for (const char *name : { "a", "main", "v1.2-rc_3", "CONSOLE", "com10",
                              "nul-run", "x.con" })
    {
        INFO(name);
        CHECK(Reports::ValidBenchBaselineName(name));
    }
    for (const char *name :
         { "",       ".",       "..",      ".hidden", "end.",    "a..b",
           "a/b",    "a\\b",    "../x",    "C:",      "a b",     "a*",
           "a?",     "a\"",     "a<b",     "a|b",     "a\n",     "CON",
           "con",    "Prn",     "aux.txt", "NUL",     "com1",    "LPT9",
           "COM0.x", "\xC3\xA9" })
    {
        INFO(name);
        CHECK_FALSE(Reports::ValidBenchBaselineName(name));
    }
    CHECK(Reports::ValidBenchBaselineName(std::string(64, 'a')));
    CHECK_FALSE(Reports::ValidBenchBaselineName(std::string(65, 'a')));
}

TEST_CASE("--bench-baseline is taken apart",
          "[canonique][benchmark][baseline]")
{
    using Action = Reports::BenchBaselineAction;
    const auto save = Reports::ParseBenchBaseline("save:main");
    REQUIRE(save);
    CHECK(save->action == Action::kSave);
    CHECK(save->value == "main");

    const auto compare = Reports::ParseBenchBaseline("compare:v1");
    REQUIRE(compare);
    CHECK(compare->action == Action::kCompare);
    CHECK(compare->value == "v1");

    const auto file = Reports::ParseBenchBaseline("out/report.json");
    REQUIRE(file);
    CHECK(file->action == Action::kFile);
    CHECK(file->value == "out/report.json");

    CHECK_FALSE(Reports::ParseBenchBaseline(""));
    CHECK_FALSE(Reports::ParseBenchBaseline("save:"));
    CHECK_FALSE(Reports::ParseBenchBaseline("compare:../x"));
    const auto bad = Reports::ParseBenchBaseline("save:a/b");
    REQUIRE_FALSE(bad);
    CHECK_THAT(bad.GetError().Message(),
               ContainsSubstring("cannot name a baseline"));
}

TEST_CASE("The file of a baseline is named after the binary",
          "[canonique][benchmark][baseline]")
{
    const auto file = Reports::BenchBaselineFile("dir", "my tests:x", "main");
    CHECK(file
          == std::filesystem::path{ "dir" }
                 / "my_tests_x.main.baseline.json");
}

TEST_CASE("A saved baseline reads back as it was",
          "[canonique][benchmark][baseline]")
{
    const FixtureClient::Scratch scratch;
    const auto file = scratch.Path() / "nested" / "b.json";
    JsonValue document = Document({ Entry("fast", 100) });
    document.Set("commit", "abc123");
    const auto saved = Reports::SaveBenchBaseline(file, document);
    INFO((saved ? std::string{} : saved.GetError().Message()));
    REQUIRE(saved);

    const auto read = Reports::LoadBenchBaseline(file);
    REQUIRE(read);
    CHECK(read->commit == "abc123");
    CHECK(read->catch3 == document["catch3"].AsString());
    CHECK(read->platform["compiler"].AsString()
          == document["platform"]["compiler"].AsString());
    REQUIRE(read->results.size() == 1U);
    const auto &result = read->results.begin()->second;
    CHECK(result.label == "speed / fast");
    REQUIRE(result.nanoseconds);
    CHECK(*result.nanoseconds == 101.0);
    REQUIRE(result.processes.size() == 1U);
    CHECK(result.processes.front().size() == 12U);

    // Writing again replaces the file, and nothing else is left beside it.
    REQUIRE(Reports::SaveBenchBaseline(file, document));
    std::size_t files = 0;
    for (const auto &item :
         std::filesystem::directory_iterator(file.parent_path()))
    {
        static_cast<void>(item);
        ++files;
    }
    CHECK(files == 1U);
}

TEST_CASE("What cannot be compared with is not saved",
          "[canonique][benchmark][baseline]")
{
    const FixtureClient::Scratch scratch;
    const auto file = scratch.Path() / "b.json";
    const auto empty = Reports::SaveBenchBaseline(file, Document({}));
    REQUIRE_FALSE(empty);
    CHECK_THAT(empty.GetError().Message(),
               ContainsSubstring("no results"));

    JsonValue large = Document({ Entry("fast", 100) });
    large.Set("filler",
              std::string(
                  static_cast<std::size_t>(Reports::kBenchBaselineBytes), 'a'));
    const auto big = Reports::SaveBenchBaseline(file, large);
    REQUIRE_FALSE(big);
    CHECK_THAT(big.GetError().Message(), ContainsSubstring("larger than"));
    CHECK_FALSE(std::filesystem::exists(file));

    // A directory cannot be replaced by a file.
    const auto directory = scratch.Path() / "taken";
    std::filesystem::create_directories(directory / "inside");
    CHECK_FALSE(
        Reports::SaveBenchBaseline(directory, Document({ Entry("f", 1) })));
}

TEST_CASE("A report that cannot be compared with says why",
          "[canonique][benchmark][baseline]")
{
    CHECK_THAT(ReadError("[]"), ContainsSubstring("not a catch3-bench"));
    CHECK_THAT(ReadError(R"({"format":"other"})"),
               ContainsSubstring("not a catch3-bench"));
    CHECK_THAT(ReadError(R"({"format":"catch3-bench"})"),
               ContainsSubstring("no format version"));
    CHECK_THAT(ReadError(R"({"format":"catch3-bench","version":0})"),
               ContainsSubstring("no format version"));
    CHECK_THAT(ReadError(R"({"format":"catch3-bench","version":1.5})"),
               ContainsSubstring("no format version"));
    CHECK_THAT(ReadError(R"({"format":"catch3-bench","version":2})"),
               ContainsSubstring("newer Catch3"));
    CHECK_THAT(ReadError(R"({"format":"catch3-bench","version":1})"),
               ContainsSubstring("no list of benchmarks"));
    CHECK_THAT(
        ReadError(R"({"format":"catch3-bench","version":1,"benchmarks":[]})"),
        ContainsSubstring("no results"));
    CHECK_THAT(
        ReadError(
            R"({"format":"catch3-bench","version":1,"benchmarks":[3]})"),
        ContainsSubstring("damaged"));
    CHECK_THAT(ReadError(Text(R"("x":1)", R"("arguments":3)")),
               ContainsSubstring("a cell"));
    CHECK_THAT(ReadError(Text(R"("x":1)", R"("arguments":["1"])")),
               ContainsSubstring("argument"));
    CHECK_THAT(ReadError(Text(R"("x":1)", R"("type":2,"arguments":[])")),
               ContainsSubstring("a cell"));
    CHECK_THAT(ReadError(Text(R"("x":1)", R"("threads":-1,"arguments":[])")),
               ContainsSubstring("a cell"));
    CHECK_THAT(ReadError(Text(R"("nanosecondsPerIteration":"1")")),
               ContainsSubstring("a result"));
    // A report of an earlier Catch3 has no samples.
    CHECK_THAT(ReadError(Text(R"("nanosecondsPerIteration":1)")),
               ContainsSubstring("has no samples"));
    CHECK_THAT(ReadError(Text(R"("sampleNanoseconds":{})")),
               ContainsSubstring("samples"));
    CHECK_THAT(ReadError(Text(R"("sampleNanoseconds":[1,"2"])")),
               ContainsSubstring("not a finite number"));
    CHECK_THAT(ReadError(Text(R"("sampleNanoseconds":[null])")),
               ContainsSubstring("not a finite number"));
    CHECK_THAT(
        ReadError(Text(R"("sampleNanoseconds":[1,2],"processSamples":1)")),
        ContainsSubstring("the processes"));
    CHECK_THAT(
        ReadError(Text(R"("sampleNanoseconds":[1,2],"processSamples":[-2])")),
        ContainsSubstring("the processes"));
    CHECK_THAT(
        ReadError(Text(R"("sampleNanoseconds":[1,2],"processSamples":[3])")),
        ContainsSubstring("the processes"));
    CHECK_THAT(
        ReadError(Text(R"("sampleNanoseconds":[1,2],"processSamples":[1])")),
        ContainsSubstring("do not add up"));
}

TEST_CASE("A report of any size is not read",
          "[canonique][benchmark][baseline]")
{
    const std::string text(Reports::kBenchBaselineText + 1, 'a');
    CHECK_THAT(ReadError(R"({"format":"catch3-bench","version":1,)"
                         R"("benchmarks":[{"test":")"
                         + text + R"(","name":"n","cells":[]}]})"),
               ContainsSubstring("a benchmark"));

    std::string arguments = "0";
    for (std::size_t index = 0; index < Reports::kBenchBaselineArguments;
         ++index)
    {
        arguments += ",0";
    }
    CHECK_THAT(
        ReadError(Text(R"("x":1)", R"("arguments":[)" + arguments + "]")),
        ContainsSubstring("a cell"));

    std::vector<JsonValue> samples(Reports::kBenchBaselineSamples,
                                   JsonValue{ 1.0 });
    JsonValue document = *ParseJson(Text(R"("sampleNanoseconds":[1])"));
    const auto results = [&document]() -> std::vector<JsonValue> & {
        JsonValue &entries = document.MutableMembers().back().second;
        JsonValue &cells
            = entries.MutableItems()[0].MutableMembers().back().second;
        return cells.MutableItems()[0]
            .MutableMembers()
            .back()
            .second.MutableItems();
    };
    JsonValue many = results().front();
    many.Set("sampleNanoseconds", JsonValue::Array(samples));

    // One more sample than a result may have.
    samples.emplace_back(1.0);
    results().front().Set("sampleNanoseconds", JsonValue::Array(samples));
    const auto tooMany = Reports::ReadBenchMeasurements(document);
    REQUIRE_FALSE(tooMany);
    CHECK_THAT(tooMany.GetError().Message(),
               ContainsSubstring("at most 100000"));

    // One more result with that many than all may have together.
    results().assign(Reports::kBenchBaselineAllSamples
                             / Reports::kBenchBaselineSamples
                         + 1,
                     many);
    const auto together = Reports::ReadBenchMeasurements(document);
    REQUIRE_FALSE(together);
    CHECK_THAT(together.GetError().Message(),
               ContainsSubstring("more than 2000000 samples"));

    // More results than may be kept.
    many.Set("sampleNanoseconds", JsonValue::Array());
    results().assign(Reports::kBenchBaselineItems, many);
    CHECK(Reports::ReadBenchMeasurements(document));
    results().push_back(many);
    CHECK_FALSE(Reports::ReadBenchMeasurements(document));
}

TEST_CASE("A baseline file that cannot be used is an error",
          "[canonique][benchmark][baseline]")
{
    const FixtureClient::Scratch scratch;
    const auto file = scratch.Path() / "b.json";
    CHECK_THAT(LoadError(file), ContainsSubstring("not a file"));
    CHECK_THAT(LoadError(scratch.Path()), ContainsSubstring("not a file"));

    const auto write = [&file](const std::string &text) {
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
    };
    write("");
    CHECK_THAT(LoadError(file), ContainsSubstring("damaged"));
    write(Text(R"("sampleNanoseconds":[1])").substr(0, 60));
    CHECK_THAT(LoadError(file), ContainsSubstring("damaged"));
    // Out of the range of a double: not a finite number.
    write(Text(R"("sampleNanoseconds":[1e999])"));
    CHECK_THAT(LoadError(file), ContainsSubstring("damaged"));
    write(Text(R"("nanosecondsPerIteration":1)"));
    CHECK_THAT(LoadError(file), ContainsSubstring("has no samples"));

    write("{}");
    std::filesystem::resize_file(file, Reports::kBenchBaselineBytes + 1);
    CHECK_THAT(LoadError(file), ContainsSubstring("larger than 64 MiB"));
}

TEST_CASE("The same result in two runs is found by what it is",
          "[canonique][benchmark][baseline]")
{
    const auto keys = [](const std::string &test,
                         const std::string &cell,
                         const std::string &result) {
        Reports::BenchIdentities identities;
        identities.Entry(
            *ParseJson(R"({"test":")" + test + R"(","name":"n"})"));
        return identities
            .Result(*ParseJson(cell),
                    *ParseJson(R"({"name":")" + result + R"("})"))
            .key;
    };
    const std::string plain = R"({"type":"","arguments":[]})";
    const std::set<std::string> all{
        keys("t", plain, "n"),
        keys("u", plain, "n"),
        keys("t", plain, "m"),
        keys("t", R"({"type":"int","arguments":[]})", "n"),
        keys("t", R"({"type":"","arguments":[8]})", "n"),
        keys("t", R"({"type":"","arguments":[8,8]})", "n"),
        keys("t", R"({"type":"","arguments":[],"threads":8})", "n"),
    };
    CHECK(all.size() == 7U);

    // Two of the same in one run stay two.
    Reports::BenchIdentities identities;
    const JsonValue entry = *ParseJson(R"({"test":"t","name":"n"})");
    const JsonValue cell = *ParseJson(plain);
    const JsonValue result = *ParseJson(R"({"name":"n"})");
    identities.Entry(entry);
    const auto first = identities.Result(cell, result);
    CHECK(identities.Result(cell, result).key != first.key);
    identities.Entry(entry);
    CHECK(identities.Result(cell, result).key != first.key);
    CHECK(first.label == "t / n");
}

TEST_CASE("Only a slower result is a regression",
          "[canonique][benchmark][baseline]")
{
    const auto baseline = Measurements(Document({ Entry("work", 100) }));
    for (const auto &[nanoseconds, verdict] :
         { std::pair<std::int64_t, std::string>{ 200, "slower" },
           std::pair<std::int64_t, std::string>{ 100, "equivalent" },
           std::pair<std::int64_t, std::string>{ 50, "faster" } })
    {
        INFO(verdict);
        JsonValue now = Document({ Entry("work", nanoseconds) });
        const auto summary
            = Reports::CompareBenchDocument(now, baseline, "main", {});
        CHECK(Against(now)["verdict"].AsString() == verdict);
        CHECK(summary.compared == 1U);
        CHECK(summary.regressions.size()
              == (verdict == "slower" ? 1U : 0U));
        CHECK(summary.warnings.empty());
        CHECK(now["baselineRun"]["source"].AsString() == "main");
        CHECK(now["version"].AsUnsigned() == 1U);
    }

    JsonValue slower = Document({ Entry("work", 200) });
    static_cast<void>(
        Reports::CompareBenchDocument(slower, baseline, "main", {}));
    const JsonValue &against = Against(slower);
    CHECK(against["nanosecondsPerIteration"].AsNumber() == 101.0);
    CHECK(against["relativeChange"].AsNumber() > 0.9);
    CHECK(against["relativeLower"].AsNumber() > 0.03);
    CHECK(against["pValue"].AsNumber() < 0.05);
    CHECK(against["cliffsDelta"].AsNumber() == 1.0);
    CHECK(against["processes"].AsUnsigned() == 1U);
    CHECK(Strings(slower["baselineRun"]["regressions"])
          == std::vector<std::string>{ "speed / work" });
}

TEST_CASE("A slower benchmark of a quarantined test fails no run",
          "[canonique][benchmark][baseline]")
{
    const auto baseline = Measurements(Document({ Entry("work", 100) }));
    JsonValue now = Document({ Entry("work", 200) });
    const auto summary
        = Reports::CompareBenchDocument(now, baseline, "main", { "speed" });
    CHECK(summary.regressions.empty());
    CHECK(summary.quarantined == std::vector<std::string>{ "speed / work" });
    CHECK(Strings(now["baselineRun"]["quarantined"]).size() == 1U);
}

TEST_CASE("Results on one side alone are named",
          "[canonique][benchmark][baseline]")
{
    const auto baseline
        = Measurements(Document({ Entry("kept", 100), Entry("gone", 100) }));
    JsonValue now = Document({ Entry("kept", 100), Entry("new", 500) });
    const auto summary
        = Reports::CompareBenchDocument(now, baseline, "main", {});
    CHECK(summary.compared == 1U);
    CHECK(summary.regressions.empty());
    CHECK(summary.onlyCurrent == std::vector<std::string>{ "speed / new" });
    CHECK(summary.onlyBaseline == std::vector<std::string>{ "speed / gone" });
    CHECK(Against(now, 1)["reason"].AsString() == "not in the baseline");
    CHECK(Against(now, 1)["verdict"].IsNull());
}

TEST_CASE("A time that one side does not know is not compared",
          "[canonique][benchmark][baseline]")
{
    // Work that takes no time at all is within the overhead.
    const auto nothing = [] {
        FakeSystem system;
        JsonValue entry = Detail::BenchEntryJson(Bench::Bench("work", system)
                                                     .epochs(12)
                                                     .iterations(4)
                                                     .run([] {
                                                     }));
        entry.Set("test", "speed");
        return entry;
    };
    const auto known = Measurements(Document({ Entry("work", 100) }));
    const auto unknown = Measurements(Document({ nothing() }));

    JsonValue now = Document({ nothing() });
    auto summary = Reports::CompareBenchDocument(now, known, "main", {});
    CHECK(Against(now)["reason"].AsString() == "the time is unknown");
    CHECK(summary.compared == 0U);
    CHECK(summary.regressions.empty());

    now = Document({ Entry("work", 100) });
    summary = Reports::CompareBenchDocument(now, unknown, "main", {});
    CHECK(Against(now)["reason"].AsString()
          == "the baseline does not know its time");
    CHECK(summary.regressions.empty());
}

TEST_CASE("Runs measured differently are warned about",
          "[canonique][benchmark][baseline]")
{
    JsonValue old = Document({ Entry("work", 100) });
    JsonValue platform = old["platform"];
    platform.Set("processor", "another processor");
    platform.Set("threads", 1000);
    platform.Set("system", "Plan 9");
    platform.Set("architecture", "mips");
    platform.Set("compiler", "tcc");
    platform.Set("build", "unknown build");
    old.Set("platform", platform);
    old.Set("catch3", "0.0.1");
    JsonValue now = Document({ Entry("work", 100) });
    const auto summary = Reports::CompareBenchDocument(
        now, Measurements(old), "main", {});
    std::string warnings;
    for (const auto &warning : summary.warnings)
    {
        warnings += warning + "\n";
    }
    CHECK_THAT(warnings, ContainsSubstring("processor"));
    CHECK_THAT(warnings, ContainsSubstring("hardware threads"));
    CHECK_THAT(warnings, ContainsSubstring("Plan 9"));
    CHECK_THAT(warnings, ContainsSubstring("mips"));
    CHECK_THAT(warnings, ContainsSubstring("tcc"));
    CHECK_THAT(warnings, ContainsSubstring("unknown build"));
    CHECK_THAT(warnings, ContainsSubstring("engine version"));
    CHECK(summary.warnings.size() == 7U);
    CHECK(Strings(now["baselineRun"]["warnings"]) == summary.warnings);

    // A report that says nothing of its machine.
    old = Reports::BenchDocument("binary", { Entry("work", 100) });
    const auto silent = Reports::CompareBenchDocument(
        now, Measurements(old), "main", {});
    REQUIRE(silent.warnings.size() == 1U);
    CHECK_THAT(silent.warnings.front(), ContainsSubstring("does not say"));
}

TEST_CASE("One process against several is warned about",
          "[canonique][benchmark][baseline]")
{
    const auto pooled = [](std::int64_t nanoseconds) {
        auto entries = Detail::PoolBenchEntries(
            { { Entry("work", nanoseconds) }, { Entry("work", nanoseconds) } });
        entries.front().Set("test", "speed");
        return entries.front();
    };
    const auto baseline = Measurements(Document({ pooled(100) }));
    REQUIRE(baseline.results.begin()->second.processes.size() == 2U);

    JsonValue several = Document({ pooled(100) });
    CHECK(Reports::CompareBenchDocument(several, baseline, "main", {})
              .warnings.empty());
    JsonValue one = Document({ Entry("work", 100) });
    const auto summary
        = Reports::CompareBenchDocument(one, baseline, "main", {});
    REQUIRE(summary.warnings.size() == 1U);
    CHECK_THAT(summary.warnings.front(), ContainsSubstring("one process"));
}

TEST_CASE("Every format shows what a run is against its baseline",
          "[canonique][benchmark][baseline]")
{
    const auto baseline
        = Measurements(Document({ Entry("work", 100), Entry("gone", 100) }));
    JsonValue now = Document({ Entry("work", 200) });
    static_cast<void>(
        Reports::CompareBenchDocument(now, baseline, "main", {}));
    const auto counters = Bench::BenchCounterMode::kAuto;

    for (const std::string &text : { Reports::BenchTable(now, counters),
                                     Reports::BenchMarkdown(now, counters) })
    {
        INFO(text);
        CHECK_THAT(text, ContainsSubstring("vs saved run"));
        CHECK_THAT(text, ContainsSubstring("slower (+"));
        CHECK_THAT(text, ContainsSubstring("compared with the baseline"));
        CHECK_THAT(text, ContainsSubstring("speed / gone"));
    }
    const std::string csv = Reports::BenchCsv(now);
    CHECK_THAT(csv, ContainsSubstring(",saved_verdict,"));
    CHECK_THAT(csv, ContainsSubstring(",slower,101,"));
    CHECK_THAT(now.ToString(), ContainsSubstring(R"("baselineRun")"));
}

TEST_CASE("Every format says how many processes there were",
          "[canonique][benchmark][processes]")
{
    auto entries = Detail::PoolBenchEntries(
        { { Entry("work", 100) }, { Entry("work", 300) } });
    entries.front().Set("test", "speed");
    const JsonValue now = Document({ entries.front() });
    const auto counters = Bench::BenchCounterMode::kAuto;
    for (const std::string &text : { Reports::BenchTable(now, counters),
                                     Reports::BenchMarkdown(now, counters) })
    {
        INFO(text);
        CHECK_THAT(text, ContainsSubstring("Process medians"));
        CHECK_THAT(text, ContainsSubstring("(2)"));
        CHECK_THAT(text, ContainsSubstring("several processes"));
    }
    const std::string csv = Reports::BenchCsv(now);
    CHECK_THAT(csv, ContainsSubstring(",processes,process_median_min_ns,"));
    CHECK_THAT(csv, ContainsSubstring(",2,101,301,"));

    // One process has no column for them.
    const JsonValue single = Document({ Entry("work", 100) });
    CHECK_THAT(Reports::BenchTable(single, counters),
               !ContainsSubstring("Process medians"));
}
