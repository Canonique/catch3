// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// The --bench options and catch3.json keys, what Bench and BenchGroup do with
// them, and the reports of a real test binary.

#include <Canonique/BenchmarkEngine.hpp>
#include <Canonique/Catch3/Benchmark.hpp>
#include <Progmasoft/Catch3/Matchers/String.hpp>
#include <Progmasoft/Catch3/Results.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <Progmasoft/Runner/Options.hpp>
#include <Progmasoft/Runner/ProjectConfig.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "../Progmasoft/RunnerFixtureClient.hpp"
#include "BenchmarkFakes.hpp"

namespace
{
    namespace Runner = Progmasoft::Catch3::Runner;
    namespace Bench = Canonique::Catch3;
    using BenchmarkFakes::FakeSystem;
    using BenchmarkFakes::Taking;
    using Catch::Matchers::ContainsSubstring;
    using std::chrono::nanoseconds;

    Runner::Options
    Parse(const std::vector<std::string> &arguments, Runner::Options base = {})
    {
        auto options = Runner::ParseOptions(arguments, std::move(base));
        INFO((options ? std::string{} : options.GetError().Message()));
        REQUIRE(options);
        return std::move(*options);
    }

    std::string
    ParseError(const std::vector<std::string> &arguments)
    {
        const auto options = Runner::ParseOptions(arguments);
        REQUIRE(!options);
        return options.GetError().Message();
    }

    /// The command line read in a directory whose catch3.json holds `config`.
    Runner::Expected<Runner::Options>
    ReadWith(const FixtureClient::Scratch &scratch,
             const std::string &config,
             const std::vector<std::string> &arguments)
    {
        std::ofstream(scratch.Path() / "catch3.json", std::ios::trunc)
            << config;
        return Runner::ParseCommandLine(arguments, scratch.Path());
    }

    /// A fake machine with settings of its own.
    class ConfiguredSystem final: public FakeSystem
    {
    public:
        Bench::BenchSettings settings;
        std::vector<Bench::EnvironmentFinding> findings;
        std::vector<int> pinned;
        bool isPinned = false;
        bool wasAuditedPinned = false;
        std::vector<Bench::BenchReport> published;

        const Bench::BenchSettings &
        Settings() const noexcept override
        {
            return settings;
        }

        std::shared_ptr<void>
        Pin(int cpu) override
        {
            pinned.push_back(cpu);
            isPinned = true;
            return { this, [](ConfiguredSystem *system) {
                        system->isPinned = false;
                    } };
        }

        std::vector<Bench::EnvironmentFinding>
        Audit(const Bench::BuildFacts & /*build*/) override
        {
            wasAuditedPinned = isPinned;
            return findings;
        }

        void
        Publish(const Bench::BenchReport &report) override
        {
            published.push_back(report);
        }
    };

    Runner::CapturedRun
    RunBenchmarks(std::vector<std::string> arguments)
    {
        arguments.insert(arguments.begin(), { "--no-history", "--no-config" });
        auto run = FixtureClient::RunPlain(std::move(arguments));
        INFO(run.output << run.errors);
        REQUIRE(run.status.kind == Runner::ExitStatus::Kind::kExited);
        return run;
    }
} // namespace

TEST_CASE("The --bench options are typed and checked",
          "[canonique][benchmark][options]")
{
    const auto options = Parse({ "--bench",
                                 "--bench-precision=2.5",
                                 "--bench-min-time",
                                 "0.25",
                                 "--bench-max-time=10",
                                 "--bench-warmup=0",
                                 "--bench-interleave=off",
                                 "--bench-pin-cpu=3",
                                 "--bench-counters=all",
                                 "--bench-alloc",
                                 "--bench-strict",
                                 "--bench-no-assert",
                                 "--bench-threshold=5",
                                 "--bench-confidence=0.99",
                                 "--bench-format=csv" });
    const auto &settings = options.bench.settings;
    const auto &typed = settings.commandLine;
    CHECK(options.bench.only);
    CHECK(typed.precision == 0.025);
    CHECK(typed.minimumTime == nanoseconds(250000000));
    CHECK(typed.maximumTime == nanoseconds(10000000000LL));
    CHECK(typed.warmup == nanoseconds(0));
    CHECK(!settings.interleave);
    CHECK(settings.pinCpu == 3);
    CHECK(typed.counters == Bench::BenchCounterMode::kAll);
    CHECK(typed.trackAllocations == true);
    CHECK(settings.strict);
    CHECK(settings.noAssert);
    CHECK(typed.threshold == 0.05);
    CHECK(typed.confidence == 0.99);
    CHECK(!settings.project.precision);
    CHECK(options.bench.format == Bench::BenchReportFormat::kCsv);

    // A worker reads the same settings from the arguments it is given.
    const auto worker = Parse(Runner::WorkerArguments(options));
    const auto &received = worker.bench.settings;
    CHECK(received.commandLine.precision == typed.precision);
    CHECK(received.commandLine.minimumTime == typed.minimumTime);
    CHECK(received.commandLine.warmup == typed.warmup);
    CHECK(received.commandLine.counters == typed.counters);
    CHECK(received.commandLine.trackAllocations == true);
    CHECK(received.commandLine.confidence == typed.confidence);
    CHECK(received.interleave == settings.interleave);
    CHECK(received.pinCpu == settings.pinCpu);
    CHECK(received.noAssert);
    CHECK(!received.project.precision);

    const auto none = Parse({});
    CHECK(!none.bench.only);
    CHECK(!none.bench.settings.commandLine.precision);
    CHECK(!none.bench.settings.project.precision);
    CHECK(none.bench.settings.interleave);
    CHECK(none.bench.format == Bench::BenchReportFormat::kConsole);

    const std::string help = Runner::HelpText("tests");
    CHECK_THAT(help,
               ContainsSubstring("\nBenchmarks (a value typed here wins over "
                                 "the code):\n"));
    CHECK_THAT(help, ContainsSubstring("--bench-format=console|json"));
    CHECK_THAT(help, ContainsSubstring("--bench-precision=PCT"));
    // The runner's switches for its workers are not shown.
    CHECK_THAT(help, !ContainsSubstring("catch3-project"));
}

TEST_CASE("A wrong --bench option is named with what it takes",
          "[canonique][benchmark][options]")
{
    const std::vector<std::pair<std::string, std::string>> cases{
        { "--bench-precision=0", "above 0 and at most 100, not '0'" },
        { "--bench-precision=101", "at most 100, not '101'" },
        { "--bench-precision=-1", "not '-1'" },
        { "--bench-precision=nan", "not 'nan'" },
        { "--bench-precision=", "not ''" },
        { "--bench-threshold=0", "above 0 and at most 100" },
        { "--bench-min-time=0", "from 0.000000001 to 3600, not '0'" },
        { "--bench-min-time=inf", "not 'inf'" },
        { "--bench-max-time=1e9", "not '1e9'" },
        { "--bench-max-time=3601", "to 3600, not '3601'" },
        { "--bench-max-time=99999999999999999999", "to 3600" },
        { "--bench-warmup=-0.5", "seconds from 0 to 3600" },
        { "--bench-confidence=0", "above 0 and below 1" },
        { "--bench-confidence=1", "above 0 and below 1" },
        { "--bench-interleave=yes", "one of on, off, not 'yes'" },
        { "--bench-counters=some", "one of auto, all, none, not 'some'" },
        { "--bench-format=xml",
          "one of console, json, markdown, csv, not 'xml'" },
        { "--bench-pin-cpu=-1", "a CPU number from 0 to 65535" },
        { "--bench-pin-cpu=65536", "a CPU number from 0 to 65535" },
        { "--bench-alloc=yes", "takes no value" },
        { "--bench-format", "needs a value: --bench-format=console" },
    };
    for (const auto &[argument, expected] : cases)
    {
        CAPTURE(argument);
        const std::string message = ParseError({ argument });
        CHECK_THAT(message, ContainsSubstring(expected));
        CHECK_THAT(message,
                   ContainsSubstring(argument.substr(0, argument.find('='))));
    }
    CHECK(ParseError({ "--bench-alloc", "--bench-alloc" })
          == "--bench-alloc is given twice");
    CHECK(ParseError({ "--bench-precision=1", "--bench-precision=1" })
          == "--bench-precision is given twice");
    CHECK_THAT(ParseError({ "--bench", "--skip-benchmarks" }),
               ContainsSubstring("give one of them"));
}

TEST_CASE("The command line wins over catch3.json for benchmarks",
          "[canonique][benchmark][options]")
{
    const FixtureClient::Scratch scratch;
    const auto merged = ReadWith(
        scratch,
        R"({"version": 1, "bench": true, "bench-precision": 4,
            "bench-min-time": 2, "bench-max-time": 8,
            "bench-interleave": "off", "bench-counters": "none",
            "bench-format": "json", "bench-alloc": true})",
        { "--bench-precision=1", "--bench-interleave=on", "--jobs=3" });
    INFO((merged ? std::string{} : merged.GetError().Message()));
    REQUIRE(merged);
    CHECK(merged->bench.only);
    const auto &settings = merged->bench.settings;
    CHECK(settings.commandLine.precision == 0.01);
    CHECK(settings.project.precision == 0.04);
    CHECK(settings.interleave);
    CHECK(settings.project.minimumTime == nanoseconds(2000000000));
    CHECK(!settings.commandLine.minimumTime);
    CHECK(settings.project.counters == Bench::BenchCounterMode::kNone);
    CHECK(settings.project.trackAllocations == true);
    CHECK(merged->bench.format == Bench::BenchReportFormat::kJson);
    CHECK(merged->jobs == 3);

    // Each option is passed on once, with whose it is.
    const auto arguments = Runner::WorkerArguments(*merged);
    int precisions = 0;
    for (const auto &argument : arguments)
    {
        precisions += argument.rfind("--bench-precision=", 0) == 0 ? 1 : 0;
    }
    CHECK(precisions == 1);
    const auto worker = Parse(arguments);
    const auto &received = worker.bench.settings;
    CHECK(received.commandLine.precision == 0.01);
    CHECK(!received.project.precision);
    CHECK(received.project.minimumTime == nanoseconds(2000000000));
    CHECK(!received.commandLine.minimumTime);
    CHECK(received.project.maximumTime == nanoseconds(8000000000LL));
    CHECK(received.project.counters == Bench::BenchCounterMode::kNone);
    CHECK(!received.commandLine.counters);
    CHECK(received.project.trackAllocations == true);
    CHECK(received.interleave);

    const auto skipped = ReadWith(scratch,
                                  R"({"version": 1, "bench": true})",
                                  { "--skip-benchmarks" });
    REQUIRE(skipped);
    CHECK(skipped->skipBenchmarks);
    CHECK(!skipped->bench.only);

    const auto chosen = ReadWith(scratch,
                                 R"({"version": 1, "skip-benchmarks": true})",
                                 { "--bench" });
    REQUIRE(chosen);
    CHECK(!chosen->skipBenchmarks);
    CHECK(chosen->bench.only);
    CHECK(chosen->jobs == 1);
    CHECK(chosen->testSpecs == std::vector<std::string>{ "[!benchmark]" });
}

TEST_CASE("A wrong benchmark key of catch3.json is named",
          "[canonique][benchmark][options]")
{
    const FixtureClient::Scratch scratch;
    const auto error = [&](const std::string &keys) {
        const auto options
            = ReadWith(scratch, "{\"version\": 1, " + keys + "}", {});
        REQUIRE(!options);
        return options.GetError().Message();
    };
    CHECK_THAT(error(R"("bench-precision": 0)"),
               ContainsSubstring("\"bench-precision\": --bench-precision"));
    CHECK_THAT(error(R"("bench-min-time": -1)"),
               ContainsSubstring("\"bench-min-time\" takes a number"));
    CHECK_THAT(error(R"("bench-alloc": 1)"),
               ContainsSubstring("\"bench-alloc\" takes true or false"));
    CHECK_THAT(error(R"("bench-interleave": true)"),
               ContainsSubstring("\"bench-interleave\" takes a string"));
    CHECK_THAT(error(R"("bench-format": "yaml")"),
               ContainsSubstring("console, json, markdown, csv"));
    CHECK_THAT(error(R"("bench-pin-cpu": 1.5)"),
               ContainsSubstring("\"bench-pin-cpu\" takes a whole number"));
    CHECK_THAT(error(R"("bench": true, "skip-benchmarks": true)"),
               ContainsSubstring("cannot both be true"));
    CHECK_THAT(error(R"("bench-alloc": true, "bench-alloc": true)"),
               ContainsSubstring("appears twice"));
    CHECK_THAT(error(R"("bench-min-time": 2, "bench-max-time": 1)"),
               ContainsSubstring("--bench-min-time is above"));

    const auto crossed = Runner::ParseCommandLine(
        { "--no-config", "--bench-min-time=2", "--bench-max-time=1" },
        scratch.Path());
    REQUIRE(!crossed);
    CHECK(crossed.GetError().Message()
          == "--bench-min-time is above --bench-max-time");

    // Times of different sources may cross: the higher one wins.
    CHECK(ReadWith(scratch, R"({"version": 1, "bench-min-time": 5})", {}));
    CHECK(ReadWith(scratch,
                   R"({"version": 1, "bench-min-time": 5})",
                   { "--bench-max-time=1" }));
    CHECK(ReadWith(scratch,
                   R"({"version": 1, "bench-min-time": 5,
                       "bench-max-time": 1})",
                   { "--bench-max-time=6" }));
    CHECK(ReadWith(scratch, R"({"version": 1})", { "--bench-min-time=5" }));
}

#if defined(__linux__) || defined(_WIN32)
TEST_CASE("A CPU that is not there is refused",
          "[canonique][benchmark][options]")
{
    const FixtureClient::Scratch scratch;
    const auto options
        = Runner::ParseCommandLine({ "--no-config", "--bench-pin-cpu=65535" },
                                   scratch.Path());
    REQUIRE(!options);
    CHECK_THAT(options.GetError().Message(),
               ContainsSubstring("--bench-pin-cpu=65535"));
}
#endif

TEST_CASE("The code of a benchmark refines catch3.json",
          "[canonique][benchmark][settings]")
{
    ConfiguredSystem system;
    system.settings.project.maximumTime = nanoseconds(3000);
    system.settings.project.confidence = 0.9;
    system.settings.project.threshold = 0.25;
    system.settings.project.counters = Bench::BenchCounterMode::kNone;
    system.settings.project.trackAllocations = true;

    const auto outside
        = Bench::Bench("outside", system).iterations(10).run(Taking(100));
    CHECK(outside.confidence == 0.9);
    CHECK(outside.threshold == 0.25);
    REQUIRE(outside.cells.size() == 1);
    CHECK(outside.cells[0].stopReason == Bench::BenchStopReason::kMaximumTime);
    CHECK(outside.cells[0].epochs == 3);
    const auto &result = outside.cells[0].results.at(0);
    CHECK(result.Of(Bench::Counter::kCycles).reason
          == "counters are switched off");
    CHECK(result.allocationsReason != "allocations were not tracked");
    CHECK(system.opened == 0);

    const auto code = Bench::Bench("code", system)
                          .iterations(10)
                          .maxTime(nanoseconds(5000))
                          .confidence(0.8)
                          .threshold(0.5)
                          .counters(true)
                          .trackAllocations(false)
                          .run(Taking(100));
    CHECK(code.confidence == 0.8);
    CHECK(code.threshold == 0.5);
    CHECK(code.cells.at(0).epochs == 5);
    CHECK(code.cells.at(0).results.at(0).allocationsReason
          == "allocations were not tracked");
    CHECK(system.opened > 0);
    CHECK(system.published.size() == 2);
}

TEST_CASE("A typed option wins over the code of a benchmark",
          "[canonique][benchmark][settings]")
{
    ConfiguredSystem system;
    system.settings.commandLine.maximumTime = nanoseconds(3000);
    system.settings.commandLine.confidence = 0.9;
    system.settings.commandLine.threshold = 0.25;
    system.settings.commandLine.counters = Bench::BenchCounterMode::kNone;
    system.settings.commandLine.trackAllocations = true;

    const auto report = Bench::Bench("code", system)
                            .iterations(10)
                            .maxTime(nanoseconds(5000))
                            .confidence(0.8)
                            .threshold(0.5)
                            .counters(true)
                            .trackAllocations(false)
                            .run(Taking(100));
    CHECK(report.confidence == 0.9);
    CHECK(report.threshold == 0.25);
    CHECK(report.cells.at(0).epochs == 3);
    const auto &result = report.cells.at(0).results.at(0);
    CHECK(result.Of(Bench::Counter::kCycles).reason
          == "counters are switched off");
    CHECK(result.allocationsReason != "allocations were not tracked");
    CHECK(system.opened == 0);

    for (const auto mode :
         { Bench::BenchCounterMode::kAuto, Bench::BenchCounterMode::kAll })
    {
        system.settings.commandLine.counters = mode;
        const int before = system.opened;
        const auto read = Bench::Bench("unwilling", system)
                              .epochs(1)
                              .iterations(1)
                              .counters(false)
                              .run(Taking(100));
        CHECK(read.cells.size() == 1);
        CHECK(system.opened > before);
    }
}

TEST_CASE("Each typed value replaces that of the code",
          "[canonique][benchmark][settings]")
{
    namespace Detail = Canonique::Catch3::Detail;
    Detail::BenchOptions code;
    Detail::SetPrecision(code, 0.5);
    Detail::SetWarmup(code, nanoseconds(7));
    Detail::SetMinimumTime(code, nanoseconds(10));
    Detail::SetEpochs(code, 4);
    Detail::SetIterations(code, 6);

    Bench::BenchSettings settings;
    settings.project.precision = 0.1;
    // The builder has the project's values already.
    CHECK(Detail::ResolveBenchOptions(code, settings).precision == 0.5);

    settings.commandLine.precision = 0.01;
    settings.commandLine.warmup = nanoseconds(0);
    settings.commandLine.minimumTime = nanoseconds(20);
    const auto run = Detail::ResolveBenchOptions(code, settings);
    CHECK(run.precision == 0.01);
    CHECK(run.warmup == nanoseconds(0));
    CHECK(run.minimumTime == nanoseconds(20));
    // No option speaks of these.
    CHECK(run.epochs == 4);
    CHECK(run.iterations == 6);
}

TEST_CASE("Of times that cross, the higher source wins",
          "[canonique][benchmark][settings]")
{
    ConfiguredSystem system;
    // An epoch of Taking(100) and 10 iterations is 1000 ns on the fake clock.
    const auto epochs = [&system](std::optional<nanoseconds> minimum,
                                  std::optional<nanoseconds> maximum) {
        Bench::Bench bench("times", system);
        bench.iterations(10).precision(0.0);
        if (minimum)
        {
            bench.minTime(*minimum);
        }
        if (maximum)
        {
            bench.maxTime(*maximum);
        }
        return bench.run(Taking(100)).cells.at(0).epochs;
    };
    const nanoseconds shorter(25000);
    const nanoseconds longer(40000);

    // A typed minimum over a maximum of the code, and the other way round.
    system.settings.commandLine.minimumTime = longer;
    CHECK(epochs(std::nullopt, shorter) == 40);
    system.settings.commandLine = {};
    system.settings.commandLine.maximumTime = shorter;
    CHECK(epochs(longer, std::nullopt) == 25);

    // The code over catch3.json, whichever of the two it sets.
    system.settings.commandLine = {};
    system.settings.project.minimumTime = longer;
    CHECK(epochs(std::nullopt, shorter) == 25);
    system.settings.project = {};
    system.settings.project.maximumTime = shorter;
    CHECK(epochs(longer, std::nullopt) == 40);

    // A typed value over catch3.json.
    system.settings.commandLine.minimumTime = longer;
    CHECK(epochs(std::nullopt, std::nullopt) == 40);

    // catch3.json and a typed option over the default of 100 ms.
    system.settings = {};
    system.settings.commandLine.maximumTime = shorter;
    CHECK(epochs(std::nullopt, std::nullopt) == 25);

    // Both of one source: the maximum ends the run, as ever.
    system.settings = {};
    CHECK(epochs(longer, shorter) == 25);
}

TEST_CASE("Skipped benchmarks measure nothing and hold no budget",
          "[canonique][benchmark][settings]")
{
    ConfiguredSystem system;
    system.settings.skip = true;
    int calls = 0;

    const auto report = Bench::BenchGroup("skipped", system)
                            .expectMaxLatency(nanoseconds(1))
                            .baseline("base",
                                      [&] {
                                          ++calls;
                                      })
                            .run();
    CHECK(report.cells.empty());
    CHECK(report.name == "skipped");
    CHECK(calls == 0);
    CHECK(system.reports.empty());
    CHECK(system.published.empty());
}

TEST_CASE("--bench-no-assert keeps the budgets out of the verdict",
          "[canonique][benchmark][settings]")
{
    ConfiguredSystem system;
    system.settings.noAssert = true;

    const auto report = Bench::Bench("slow", system)
                            .epochs(3)
                            .iterations(10)
                            .expectMaxLatency(nanoseconds(1))
                            .run(Taking(100));
    CHECK(!report.Passed());
    CHECK(system.reports.empty());
}

TEST_CASE("Without interleaving each candidate runs alone",
          "[canonique][benchmark][settings]")
{
    ConfiguredSystem system;
    system.settings.interleave = false;
    std::string order;

    const auto report = Bench::BenchGroup("in turn", system)
                            .epochs(3)
                            .iterations(1)
                            .baseline("a",
                                      [&] {
                                          order += 'a';
                                      })
                            .candidate("b",
                                       [&] {
                                           order += 'b';
                                       })
                            .run();
    CHECK(order == "aaabbb");
    REQUIRE(report.cells.size() == 1);
    CHECK(report.cells[0].epochs == 3);
    CHECK(report.cells[0].results.size() == 2);

    // The number of iterations of each is found in its own turn too.
    std::string found;
    const auto taking = [&](char name) {
        return [&found, name] {
            if (found.empty() || found.back() != name)
            {
                found += name;
            }
            BenchmarkFakes::ManualClock::Advance(1000);
        };
    };
    static_cast<void>(Bench::BenchGroup("found in turn", system)
                          .epochs(2)
                          .baseline("a", taking('a'))
                          .candidate("b", taking('b'))
                          .run());
    CHECK(found == "ab");
}

TEST_CASE("Only a thread that measures alone is pinned",
          "[canonique][benchmark][settings]")
{
    ConfiguredSystem system;
    system.settings.pinCpu = 2;

    const auto single = Bench::Bench("single", system)
                            .epochs(1)
                            .iterations(1)
                            .run(Taking(100));
    CHECK(single.cells.size() == 1);
    // Around the calibration, then around the cell.
    CHECK(system.pinned == std::vector<int>{ 2, 2 });
    CHECK(system.wasAuditedPinned);

    system.pinned.clear();
    const auto threaded = Bench::Bench("threaded", system)
                              .epochs(1)
                              .iterations(1)
                              .threads({ 2 })
                              .run(Taking(100));
    CHECK(threaded.cells.size() == 1);
    CHECK(system.pinned == std::vector<int>{ 2 });
    CHECK(!system.wasAuditedPinned);
}

TEST_CASE("--bench-strict fails a benchmark that is disturbed",
          "[canonique][benchmark][settings]")
{
    ConfiguredSystem system;
    system.findings = {
        { Bench::EnvironmentCheck::kTurbo,
          Bench::EnvironmentVerdict::kWarning,
          "turbo is on" },
        { Bench::EnvironmentCheck::kFrequencyGovernor,
          Bench::EnvironmentVerdict::kUnknown,
          "no governor can be read" },
    };
    const auto run = [&] {
        return Bench::Bench("noisy", system)
            .epochs(1)
            .iterations(1)
            .run(Taking(100));
    };

    CHECK(run().environment.size() == 2);
    CHECK(system.reports.empty());

    system.settings.strict = true;
    const auto report = run();
    CHECK(report.cells.size() == 1);
    REQUIRE(system.reports.size() == 1);
    CHECK(!system.reports[0].passed);
    CHECK_THAT(system.reports[0].message,
               ContainsSubstring("turbo: turbo is on"));
    CHECK_THAT(system.reports[0].message,
               !ContainsSubstring("no governor can be read"));
    CHECK_THAT(system.reports[0].file,
               ContainsSubstring("BenchmarkRunner.tests.cpp"));

    // What cannot be read is no reason to fail.
    system.reports.clear();
    system.findings.erase(system.findings.begin());
    CHECK(run().environment.size() == 1);
    CHECK(system.reports.empty());
}

TEST_CASE("A test binary writes each report format",
          "[canonique][benchmark][integration]")
{
    // The fixture's budget cannot be known, so the run fails unless told not
    // to assert.
    const auto console = RunBenchmarks({ "--bench", "--color=never" });
    CHECK(console.status.code == 42);
    CHECK_THAT(console.output, ContainsSubstring("benchmarks:"));
    CHECK_THAT(console.output, ContainsSubstring("names, \"quoted\" | piped"));
    CHECK_THAT(console.output, ContainsSubstring("zero-allocations unknown"));

    const auto json = RunBenchmarks({ "--bench", "--bench-format=json" });
    CHECK(json.status.code == 42);
    // Standard output is the document and nothing else.
    const auto document = Runner::ParseJson(json.output);
    INFO(json.output);
    REQUIRE(document);
    CHECK((*document)["format"].AsString() == "catch3-bench");
    const auto &entries = (*document)["benchmarks"].Items();
    REQUIRE(entries.size() == 2);
    CHECK(entries[0]["test"].AsString() == "fixture benchmark");
    CHECK(entries[0]["name"].AsString() == "names, \"quoted\" | piped");
    CHECK(entries[1]["cells"]
              .Items()
              .at(0)["results"]
              .Items()
              .at(0)["budgets"]
              .Items()
              .at(0)["status"]
              .AsString()
          == "unknown");
    CHECK_THAT(json.errors, ContainsSubstring("fixture benchmark budget"));

    const auto markdown = RunBenchmarks(
        { "--bench", "--bench-format=markdown", "--bench-no-assert" });
    CHECK(markdown.status.code == 0);
    CHECK(markdown.output.rfind("| Benchmark |", 0) == 0);
    CHECK_THAT(markdown.output, ContainsSubstring("\\| piped / base |"));

    const auto csv = RunBenchmarks({ "--bench",
                                     "--bench-format=csv",
                                     "--bench-no-assert",
                                     "--bench-counters=none" });
    CHECK(csv.status.code == 0);
    CHECK(csv.output.rfind("test,benchmark,candidate,", 0) == 0);
    CHECK_THAT(
        csv.output,
        ContainsSubstring("\"names, \"\"quoted\"\" | piped\",base,true,"));
}

TEST_CASE("Only the document reaches standard output in this process too",
          "[canonique][benchmark][integration]")
{
    const auto run = RunBenchmarks({ "--in-process",
                                     "--bench-format=json",
                                     "--success",
                                     "fixture prints,fixture benchmark" });
    CHECK(run.status.code == 0);
    const auto document = Runner::ParseJson(run.output);
    INFO(run.output);
    REQUIRE(document);
    CHECK((*document)["benchmarks"].Items().size() == 1);

    // --bench keeps to the benchmarks among what is named.
    const auto listed
        = RunBenchmarks({ "--bench", "--list=names", "fixture*" });
    CHECK(listed.status.code == 0);
    CHECK_THAT(listed.output, ContainsSubstring("fixture benchmark budget"));
    CHECK_THAT(listed.output, !ContainsSubstring("fixture passes"));

    const auto skipped = RunBenchmarks(
        { "--skip-benchmarks", "--bench-format=json", "[benchfixture]" });
    CHECK(skipped.status.code == 0);
    const auto empty = Runner::ParseJson(skipped.output);
    REQUIRE(empty);
    CHECK((*empty)["benchmarks"].Items().empty());
}

TEST_CASE("A benchmark report that cannot be read fails the run",
          "[canonique][benchmark][report]")
{
    Progmasoft::Catch3::RunResult run;
    run.tests.emplace_back();
    run.tests.back().attempts.emplace_back();
    auto &reports = run.tests.back().attempts.back().benchmarkReports;
    const Runner::Options options;
    std::FILE *console = std::tmpfile();
    REQUIRE(console != nullptr);

    Canonique::Catch3::Runner::BenchOutput whole(options);
    whole.Report(run, console);
    CHECK(whole.Ok());

    reports.emplace_back("{ \"name\": ");
    Canonique::Catch3::Runner::BenchOutput broken(options);
    broken.Report(run, console);
    CHECK(!broken.Ok());

    REQUIRE(std::fseek(console, 0, SEEK_SET) == 0);
    char text[128] = {};
    const std::size_t size = std::fread(text, 1, sizeof(text) - 1U, console);
    static_cast<void>(std::fclose(console));
    CHECK(std::string(text, size)
          == "Catch3: 1 benchmark report(s) could not be read\n");
}

TEST_CASE("Workers know what was typed and what catch3.json says",
          "[canonique][benchmark][integration]")
{
    const FixtureClient::Scratch scratch;
    const auto config = scratch.Path() / "catch3.json";
    std::ofstream(config)
        << R"({"version": 1, "bench-threshold": 10, "bench-confidence": 0.8,
               "bench-counters": "none"})";
    // The fixture's "budget" sets threshold(0.2) and counters(true), and
    // leaves the confidence alone.
    const std::vector<std::string> common{ "--no-history",
                                           "--config=" + config.string(),
                                           "--bench",
                                           "--bench-no-assert",
                                           "--bench-format=json" };
    for (const bool inProcess : { false, true })
    {
        CAPTURE(inProcess);
        const auto report = [&](const std::vector<std::string> &typed) {
            auto arguments = common;
            arguments.insert(arguments.end(), typed.begin(), typed.end());
            if (inProcess)
            {
                arguments.emplace_back("--in-process");
            }
            const auto run = FixtureClient::RunPlain(std::move(arguments));
            INFO(run.output << run.errors);
            CHECK(run.status.code == 0);
            auto document = Runner::ParseJson(run.output);
            REQUIRE(document);
            REQUIRE((*document)["benchmarks"].Items().size() == 2);
            return std::move(*document);
        };
        const auto switchedOff = [](const Runner::JsonValue &entry) {
            return entry["cells"]
                       .Items()
                       .at(0)["results"]
                       .Items()
                       .at(0)["counters"]
                       .Items()
                       .at(0)["reason"]
                       .AsString()
                   == "counters are switched off";
        };

        const auto configured = report({});
        const auto &silent = configured["benchmarks"].Items().at(0);
        const auto &coded = configured["benchmarks"].Items().at(1);
        CHECK(silent["threshold"].AsNumber() == 0.1);
        CHECK(coded["threshold"].AsNumber() == 0.2);
        CHECK(coded["confidence"].AsNumber() == 0.8);
        CHECK(switchedOff(silent));
        CHECK(!switchedOff(coded));

        const auto typed = report({ "--bench-threshold=30",
                                    "--bench-confidence=0.9",
                                    "--bench-counters=none" });
        for (const auto &entry : typed["benchmarks"].Items())
        {
            CHECK(entry["threshold"].AsNumber() == 0.3);
            CHECK(entry["confidence"].AsNumber() == 0.9);
            CHECK(switchedOff(entry));
        }
    }
}

TEST_CASE("A quiet run shows its table only with --bench",
          "[canonique][benchmark][integration]")
{
    const auto quiet = RunBenchmarks(
        { "-q", "--bench-no-assert", "--color=never", "[benchfixture]" });
    CHECK(quiet.status.code == 0);
    CHECK_THAT(quiet.output, !ContainsSubstring("benchmarks:"));

    const auto asked = RunBenchmarks(
        { "-q", "--bench", "--bench-no-assert", "--color=never" });
    CHECK(asked.status.code == 0);
    CHECK_THAT(asked.output, ContainsSubstring("benchmarks:"));

    const auto document = RunBenchmarks(
        { "-q", "--bench-no-assert", "--bench-format=json", "[benchfixture]" });
    CHECK(document.status.code == 0);
    const auto parsed = Runner::ParseJson(document.output);
    REQUIRE(parsed);
    CHECK((*parsed)["benchmarks"].Items().size() == 2);
}
