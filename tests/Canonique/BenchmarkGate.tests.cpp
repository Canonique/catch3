// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// --bench-processes, --bench-baseline, the gate and the history, with a real
// test binary. Its gate fixtures measure on a clock of their own, and
// CATCH3_FIXTURE_BENCH_NS says how long their work takes.

#include <Progmasoft/Catch3/Matchers/String.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <Progmasoft/Runner/Json.hpp>
#include <Progmasoft/Runner/Options.hpp>
#include <Progmasoft/Runner/ProjectConfig.hpp>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "../Progmasoft/RunnerFixtureClient.hpp"

namespace
{
    namespace Runner = Progmasoft::Catch3::Runner;
    using Catch::Matchers::ContainsSubstring;
    using FixtureClient::ExitCode;
    using FixtureClient::FixtureRun;
    using FixtureClient::Scratch;
    using Runner::JsonValue;

    constexpr std::int64_t kRegression = 42;

    std::string
    Read(const std::filesystem::path &file)
    {
        const auto text = Runner::ReadFile(file);
        INFO(file.string());
        REQUIRE(text);
        return *text;
    }

    void
    Write(const std::filesystem::path &file, const std::string &text)
    {
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
    }

    JsonValue
    Parsed(const std::string &text)
    {
        auto value = Runner::ParseJson(text);
        INFO(text);
        REQUIRE(value);
        return std::move(*value);
    }

    /// The history directory of the runs in `scratch`.
    std::filesystem::path
    History(const Scratch &scratch)
    {
        return scratch.Path() / "history";
    }

    /// The file in the history directory whose name ends in `suffix`; empty
    /// when there is none.
    std::filesystem::path
    Kept(const Scratch &scratch, const std::string &suffix)
    {
        std::error_code error;
        for (const auto &item :
             std::filesystem::directory_iterator(History(scratch), error))
        {
            const std::string name = item.path().filename().string();
            if (name.size() >= suffix.size()
                && name.compare(name.size() - suffix.size(),
                                suffix.size(),
                                suffix)
                       == 0)
            {
                return item.path();
            }
        }
        return {};
    }

    /// A run of the fixture with its history in `scratch`, on which the work
    /// of a benchmark takes `nanoseconds`.
    FixtureRun
    Run(const Scratch &scratch,
        std::vector<std::string> arguments,
        std::int64_t nanoseconds = 100,
        bool extra = false)
    {
        // First, so that a --no-history after it is what counts.
        arguments.insert(arguments.begin(),
                         "--history=" + History(scratch).string());
        std::vector<std::pair<std::string, std::string>> environment{
            { "CATCH3_FIXTURE_BENCH_NS", std::to_string(nanoseconds) }
        };
        if (extra)
        {
            environment.emplace_back("CATCH3_FIXTURE_BENCH_EXTRA", "1");
        }
        return FixtureClient::RunFixture(scratch,
                                         std::move(arguments),
                                         std::move(environment));
    }

    /// How often the fixture counted `name`.
    int
    Count(const Scratch &scratch, const std::string &name)
    {
        std::ifstream input(scratch.Path() / (name + ".count"));
        int count = 0;
        input >> count;
        return count;
    }

    /// Standard output of a run alone, which holds a document and no more.
    Runner::CapturedRun
    Document(const Scratch &scratch,
             std::vector<std::string> arguments,
             std::int64_t nanoseconds = 100)
    {
        arguments.push_back("--history=" + History(scratch).string());
        arguments.emplace_back("--no-config");
        return FixtureClient::RunPlain(
            std::move(arguments),
            { { "CATCH3_FIXTURE_STATE", scratch.Path().string() },
              { "CATCH3_FIXTURE_BENCH_NS", std::to_string(nanoseconds) } });
    }

    const JsonValue &
    FirstResult(const JsonValue &document)
    {
        return document["benchmarks"]
            .Items()[0]["cells"]
            .Items()[0]["results"]
            .Items()[0];
    }

    Runner::Expected<Runner::Options>
    ReadWith(const Scratch &scratch,
             const std::string &config,
             const std::vector<std::string> &arguments)
    {
        Write(scratch.Path() / "catch3.json", config);
        return Runner::ParseCommandLine(arguments, scratch.Path());
    }

    /// Why a command line cannot be run.
    std::string
    OptionsError(const std::vector<std::string> &arguments)
    {
        const Scratch scratch;
        const auto options = ReadWith(scratch, R"({"version": 1})", arguments);
        REQUIRE_FALSE(options);
        return options.GetError().Message();
    }

    /// Skips the test when the build has no fixture program. It has to come
    /// first: a CHECK cannot hold a skip.
    void
    RequireFixture()
    {
        static_cast<void>(FixtureClient::Fixture());
    }
} // namespace

TEST_CASE("--bench-processes and --bench-baseline are typed and checked",
          "[canonique][benchmark][gate][options]")
{
    const Scratch scratch;
    const std::string plain = R"({"version": 1})";
    const auto options
        = ReadWith(scratch,
                   plain,
                   { "--bench-processes=64", "--bench-baseline=compare:main" });
    REQUIRE(options);
    CHECK(options->bench.processes == 64U);
    CHECK(options->bench.baseline.value == "main");
    CHECK(Runner::ParseOptions({})->bench.processes == 1U);

    CHECK_THAT(OptionsError({ "--bench-processes=0" }),
               ContainsSubstring("bench-processes"));
    CHECK_THAT(OptionsError({ "--bench-processes=65" }),
               ContainsSubstring("bench-processes"));
    CHECK_THAT(OptionsError({ "--bench-processes=two" }),
               ContainsSubstring("bench-processes"));
    CHECK_THAT(OptionsError({ "--bench-baseline=save:a/b" }),
               ContainsSubstring("cannot name a baseline"));

    for (const char *other : { "--in-process", "--break", "--repeat=2" })
    {
        INFO(other);
        CHECK_THAT(OptionsError({ "--bench-processes=2", other }),
                   ContainsSubstring("cannot be used with"));
        // One process is what those give anyway.
        CHECK(ReadWith(scratch, plain, { "--bench-processes=1", other }));
    }
}

TEST_CASE("catch3.json says how many processes, and gives way",
          "[canonique][benchmark][gate][options]")
{
    const Scratch scratch;
    const std::string config = R"({"version": 1, "bench-processes": 3})";
    const auto read = ReadWith(scratch, config, {});
    REQUIRE(read);
    CHECK(read->bench.processes == 3U);
    const auto typed = ReadWith(scratch, config, { "--bench-processes=2" });
    REQUIRE(typed);
    CHECK(typed->bench.processes == 2U);

    // A default of the project does not stand in the way of debugging.
    for (const char *other : { "--in-process", "--break", "--repeat=2" })
    {
        INFO(other);
        const auto options = ReadWith(scratch, config, { other });
        REQUIRE(options);
        CHECK(options->bench.processes == 1U);
    }

    CHECK_FALSE(
        ReadWith(scratch, R"({"version": 1, "bench-processes": 0})", {}));
    CHECK_FALSE(ReadWith(scratch,
                         R"({"version": 1, "bench-baseline": "save:main"})",
                         {}));
}

TEST_CASE("A run as fast as its baseline passes the gate",
          "[canonique][benchmark][gate]")
{
    RequireFixture();
    const Scratch scratch;
    const auto saved
        = Run(scratch, { "--bench-baseline=save:main", "[gatefixture]" });
    CHECK(ExitCode(saved) == 0);
    CHECK_THAT(saved.output, ContainsSubstring("saved the baseline 'main'"));
    const auto file = Kept(scratch, ".main.baseline.json");
    REQUIRE_FALSE(file.empty());
    CHECK(Parsed(Read(file))["format"].AsString() == "catch3-bench");

    for (const std::int64_t nanoseconds : { 100, 50 })
    {
        INFO(nanoseconds);
        const auto junit = scratch.Path() / "junit.xml";
        const auto run = Run(scratch,
                             { "--bench-baseline=compare:main",
                               "--junit=" + junit.string(),
                               "[gatefixture]" },
                             nanoseconds);
        CHECK(ExitCode(run) == 0);
        CHECK_THAT(run.output, ContainsSubstring("vs saved run"));
        CHECK_THAT(
            run.output,
            ContainsSubstring(nanoseconds == 100 ? "equivalent" : "faster"));
        CHECK_THAT(Read(junit), ContainsSubstring("failures=\"0\""));
        CHECK_THAT(Read(junit), !ContainsSubstring("benchmark-regression"));
        CHECK(run.report["summary"]["benchmarkRegressions"].IsNull());
        CHECK(run.report["tests"].Items()[0]["benchmarkRegressions"].IsNull());
    }
}

TEST_CASE("A slower benchmark fails the run, and the reports say why",
          "[canonique][benchmark][gate]")
{
    RequireFixture();
    const Scratch scratch;
    CHECK(ExitCode(
              Run(scratch, { "--bench-baseline=save:main", "[gatefixture]" }))
          == 0);

    const auto junit = scratch.Path() / "junit.xml";
    const auto run = Run(scratch,
                         { "--bench-baseline=compare:main",
                           "--junit=" + junit.string(),
                           "[gatefixture]" },
                         200);
    CHECK(ExitCode(run) == kRegression);
    CHECK_THAT(run.output,
               ContainsSubstring("slower than the baseline 'main'"));

    const std::string xml = Read(junit);
    INFO(xml);
    CHECK_THAT(xml, ContainsSubstring("type=\"benchmark-regression\""));
    CHECK_THAT(xml, ContainsSubstring("1 benchmark result(s) slower"));
    CHECK_THAT(xml, ContainsSubstring("fixture gate / gate: "));
    CHECK_THAT(xml, ContainsSubstring("in the baseline 'main' (+"));
    CHECK_THAT(xml, ContainsSubstring("failures=\"1\""));
    CHECK_THAT(xml, ContainsSubstring("errors=\"0\""));

    // The test's assertions passed, and the report says both.
    const JsonValue &test = run.Test("fixture gate");
    CHECK(test["outcome"].AsString() == "passed");
    REQUIRE(test["benchmarkRegressions"].Items().size() == 1U);
    CHECK_THAT(test["benchmarkRegressions"].Items()[0].AsString(),
               ContainsSubstring("fixture gate / gate: "));
    CHECK(run.report["summary"]["benchmarkRegressions"].AsUnsigned() == 1U);
    CHECK(run.report["summary"]["failed"].AsUnsigned() == 0U);

    // Bazel's report is the same one.
    const auto bazel = scratch.Path() / "bazel.xml";
    const auto under
        = FixtureClient::RunFixture(scratch,
                                    { "--bench-baseline=compare:main",
                                      "--history=" + History(scratch).string(),
                                      "[gatefixture]" },
                                    { { "CATCH3_FIXTURE_BENCH_NS", "200" },
                                      { "BAZEL_TEST", "1" },
                                      { "XML_OUTPUT_FILE", bazel.string() } });
    CHECK(ExitCode(under) == kRegression);
}

TEST_CASE("Every format shows a regression and the run fails",
          "[canonique][benchmark][gate]")
{
    RequireFixture();
    const Scratch scratch;
    CHECK(ExitCode(
              Run(scratch, { "--bench-baseline=save:main", "[gatefixture]" }))
          == 0);
    const auto compare = [&scratch](const std::string &format) {
        auto run = Document(scratch,
                            { "--bench-baseline=compare:main",
                              "--bench-format=" + format,
                              "[gatefixture]" },
                            200);
        INFO(run.output << run.errors);
        CHECK(run.status.code == kRegression);
        CHECK_THAT(run.errors, ContainsSubstring("slower than the baseline"));
        return run.output;
    };

    const JsonValue document = Parsed(compare("json"));
    CHECK(document["version"].AsUnsigned() == 1U);
    CHECK(document["baselineRun"]["regressions"].Items().size() == 1U);
    CHECK(FirstResult(document)["baselineRun"]["verdict"].AsString()
          == "slower");
    CHECK_THAT(compare("markdown"), ContainsSubstring("vs saved run"));
    const std::string csv = compare("csv");
    CHECK_THAT(csv, ContainsSubstring("saved_verdict"));
    CHECK_THAT(csv, ContainsSubstring(",slower,"));
}

TEST_CASE("A report of an earlier run is a baseline too",
          "[canonique][benchmark][gate]")
{
    RequireFixture();
    const Scratch scratch;
    const auto report
        = Document(scratch, { "--bench-format=json", "[gatefixture]" });
    CHECK(report.status.code == 0);
    const auto file = scratch.Path() / "earlier report.json";
    Write(file, report.output);

    const auto same
        = Run(scratch,
              { "--bench-baseline=" + file.string(), "[gatefixture]" });
    CHECK(ExitCode(same) == 0);
    const auto slower
        = Run(scratch,
              { "--bench-baseline=" + file.string(), "[gatefixture]" },
              200);
    CHECK(ExitCode(slower) == kRegression);
}

TEST_CASE("Benchmarks on one side alone are named and do not fail",
          "[canonique][benchmark][gate]")
{
    RequireFixture();
    const Scratch scratch;
    CHECK(ExitCode(Run(scratch,
                       { "--bench-baseline=save:two", "[gatefixture]" },
                       100,
                       true))
          == 0);
    const auto fewer
        = Run(scratch, { "--bench-baseline=compare:two", "[gatefixture]" });
    CHECK(ExitCode(fewer) == 0);
    CHECK_THAT(fewer.output,
               ContainsSubstring("only in the baseline: fixture gate / extra"));

    CHECK(
        ExitCode(Run(scratch, { "--bench-baseline=save:one", "[gatefixture]" }))
        == 0);
    const auto more = Run(scratch,
                          { "--bench-baseline=compare:one", "[gatefixture]" },
                          100,
                          true);
    CHECK(ExitCode(more) == 0);
    CHECK_THAT(more.output, ContainsSubstring("not in the baseline"));
}

TEST_CASE("A slower benchmark in quarantine fails no run",
          "[canonique][benchmark][gate]")
{
    RequireFixture();
    const Scratch scratch;
    CHECK(
        ExitCode(Run(
            scratch,
            { "--bench-baseline=save:main", "--no-history", "[gatefixture]" }))
        == 0);
    const auto file = Kept(scratch, ".main.baseline.json");
    REQUIRE_FALSE(file.empty());
    std::string binary = file.filename().string();
    binary.resize(binary.size() - std::string{ ".main.baseline.json" }.size());
    Write(History(scratch) / (binary + ".history.json"),
          R"({"format":"catch3-history","version":1,"nextRun":2,"runs":[],)"
          R"("tests":{"fixture gate":{"results":[],)"
          R"("quarantine":{"since":1,"reason":"slow machine"}}}})");

    const auto junit = scratch.Path() / "junit.xml";
    const auto run = Run(scratch,
                         { "--bench-baseline=compare:main",
                           "--junit=" + junit.string(),
                           "[gatefixture]" },
                         200);
    CHECK(run.Test("fixture gate")["quarantined"].AsBoolean());
    CHECK(ExitCode(run) == 0);
    CHECK_THAT(run.output, ContainsSubstring("in quarantine: fixture gate"));
    CHECK_THAT(Read(junit), !ContainsSubstring("benchmark-regression"));

    const auto reported = Run(scratch,
                              { "--bench-baseline=compare:main",
                                "--quarantine=report",
                                "[gatefixture]" },
                              200);
    CHECK(ExitCode(reported) == kRegression);
}

TEST_CASE("A baseline that cannot be used stops the run before it starts",
          "[canonique][benchmark][gate]")
{
    RequireFixture();
    const Scratch scratch;
    const auto missing
        = Run(scratch, { "--bench-baseline=compare:nothing", "[gatefixture]" });
    CHECK(ExitCode(missing) == 1);
    CHECK_THAT(missing.output, ContainsSubstring("there is no baseline"));

    const auto damaged = scratch.Path() / "damaged.json";
    Write(damaged, R"({"format":"catch3-bench","version":1,"benchm)");
    const auto broken
        = Run(scratch,
              { "--bench-baseline=" + damaged.string(), "[gatefixture]" });
    CHECK(ExitCode(broken) == 1);
    CHECK_THAT(broken.output, ContainsSubstring("damaged"));

    Write(damaged, R"({"format":"catch3-bench","version":9})");
    const auto newer
        = Run(scratch,
              { "--bench-baseline=" + damaged.string(), "[gatefixture]" });
    CHECK(ExitCode(newer) == 1);
    CHECK_THAT(newer.output, ContainsSubstring("newer Catch3"));

    CHECK(Count(scratch, "gate") == 0);
}

TEST_CASE("A baseline that cannot be written fails the run",
          "[canonique][benchmark][gate]")
{
    RequireFixture();
    const Scratch scratch;
    // A file where the directory of the history would be.
    Write(History(scratch), "in the way");
    const auto run = Run(
        scratch,
        { "--bench-baseline=save:main", "--no-history", "[gatefixture]" });
    CHECK(ExitCode(run) == 1);
    CHECK_THAT(run.output, ContainsSubstring("was not saved"));
}

TEST_CASE("A shard saves no baseline", "[canonique][benchmark][gate]")
{
    RequireFixture();
    const Scratch scratch;
    // Of two shards of one test, the first runs it.
    const auto run
        = Run(scratch,
              { "--shard=0/2", "--bench-baseline=save:main", "[gatefixture]" });
    CHECK(ExitCode(run) == 1);
    CHECK_THAT(run.output, ContainsSubstring("a shard runs only a part"));
    CHECK(Kept(scratch, ".baseline.json").empty());
}

TEST_CASE("A baseline is saved only from a run with results that passed",
          "[canonique][benchmark][gate]")
{
    RequireFixture();
    const Scratch scratch;
    const auto none
        = Run(scratch, { "--bench-baseline=save:none", "fixture passes" });
    CHECK(ExitCode(none) == 0);
    CHECK_THAT(none.output, ContainsSubstring("no benchmark has a result"));

    // The benchmark ran, and an assertion after it did not hold.
    const auto failed = Run(scratch,
                            { "--bench-baseline=save:failed",
                              "--bench-processes=2",
                              "[gatefail]" });
    CHECK(ExitCode(failed) == kRegression);
    CHECK_THAT(failed.output,
               ContainsSubstring("was not saved, because the run failed"));
    CHECK(Kept(scratch, ".baseline.json").empty());
}

TEST_CASE("--bench-processes measures in fresh processes and pools them",
          "[canonique][benchmark][gate][processes]")
{
    RequireFixture();
    const Scratch scratch;
    const auto run = Document(
        scratch,
        { "--bench-processes=3", "--bench-format=json", "[gatefixture]" });
    INFO(run.errors);
    CHECK(run.status.code == 0);
    CHECK(Count(scratch, "gate") == 3);
    const JsonValue document = Parsed(run.output);
    CHECK(document["processes"].AsUnsigned() == 3U);
    CHECK(document["benchmarks"].Items()[0]["processes"].AsUnsigned() == 3U);
    const JsonValue &result = FirstResult(document);
    CHECK(result["processes"].AsUnsigned() == 3U);
    CHECK(result["samples"].AsUnsigned() == 36U);
    CHECK(result["processSamples"].Items().size() == 3U);
    CHECK(result["processMedians"].Items().size() == 3U);

    // Every process is an attempt of the test, which passed once.
    const auto report
        = Run(scratch, { "--bench-processes=2", "[gatefixture]" });
    CHECK(ExitCode(report) == 0);
    CHECK(Count(scratch, "gate") == 5);
    const JsonValue &test = report.Test("fixture gate");
    CHECK(test["attempts"].Items().size() == 2U);
    CHECK_FALSE(test["flaky"].AsBoolean());
    CHECK_THAT(report.output, ContainsSubstring("Process medians"));
}

TEST_CASE("A slower benchmark fails across processes too",
          "[canonique][benchmark][gate][processes]")
{
    RequireFixture();
    const Scratch scratch;
    CHECK(ExitCode(Run(scratch,
                       { "--bench-baseline=save:main",
                         "--bench-processes=3",
                         "[gatefixture]" }))
          == 0);
    const auto same = Run(scratch,
                          { "--bench-baseline=compare:main",
                            "--bench-processes=3",
                            "[gatefixture]" });
    CHECK(ExitCode(same) == 0);
    const auto slower = Run(scratch,
                            { "--bench-baseline=compare:main",
                              "--bench-processes=3",
                              "[gatefixture]" },
                            200);
    CHECK(ExitCode(slower) == kRegression);
}

TEST_CASE("A process that fails fails its benchmark without a retry",
          "[canonique][benchmark][gate][processes]")
{
    RequireFixture();
    const Scratch scratch;
    const auto run
        = Run(scratch, { "--bench-processes=4", "--retries=3", "[gatefail]" });
    CHECK(ExitCode(run) == kRegression);
    // The first passed, the second failed, and no other was started.
    CHECK(Count(scratch, "gate-failing-processes") == 2);
    const JsonValue &test = run.Test("fixture gate failing");
    CHECK(test["outcome"].AsString() == "failed");
    CHECK_FALSE(test["flaky"].AsBoolean());
    CHECK_THAT(run.Analysis("fixture gate failing"),
               ContainsSubstring("a process of --bench-processes failed"));
}

TEST_CASE("A test that does not say it benchmarks runs in processes too",
          "[canonique][benchmark][gate][processes]")
{
    RequireFixture();
    const Scratch scratch;
    const auto run = Run(scratch, { "--bench-processes=2", "[gateuntagged]" });
    CHECK(ExitCode(run) == 0);
    // The first run shows that there is a benchmark; two more measure it.
    CHECK(Count(scratch, "untagged") == 3);
    CHECK(run.Test("fixture gate untagged")["attempts"].Items().size() == 3U);
    CHECK_THAT(run.output, ContainsSubstring("Process medians"));
}

TEST_CASE("The history keeps the times of the benchmarks",
          "[canonique][benchmark][gate][history]")
{
    RequireFixture();
    const Scratch scratch;
    CHECK(ExitCode(Run(scratch, { "[gatefixture]" })) == 0);
    CHECK(ExitCode(Run(scratch, { "--bench-processes=2", "[gatefixture]" }))
          == 0);
    const auto file = Kept(scratch, ".history.json");
    REQUIRE_FALSE(file.empty());
    const JsonValue history = Parsed(Read(file));
    CHECK(history["version"].AsUnsigned() == 1U);
    const auto &runs = history["runs"].Items();
    REQUIRE(runs.size() == 2U);
    const auto &first = runs[0]["benchmarks"].Items();
    REQUIRE(first.size() == 1U);
    CHECK(first[0]["name"].AsString() == "fixture gate / gate");
    CHECK(first[0]["nanoseconds"].AsNumber() >= 100.0);
    CHECK(first[0]["nanoseconds"].AsNumber() <= 104.0);
    CHECK(first[0]["samples"].AsUnsigned() == 12U);
    CHECK(first[0]["processes"].AsUnsigned() == 1U);
    CHECK(runs[1]["benchmarks"].Items()[0]["processes"].AsUnsigned() == 2U);
    CHECK(runs[1]["benchmarks"].Items()[0]["samples"].AsUnsigned() == 24U);
}

TEST_CASE("--no-history keeps no times, but a baseline that was asked for",
          "[canonique][benchmark][gate][history]")
{
    RequireFixture();
    const Scratch scratch;
    CHECK(
        ExitCode(Run(
            scratch,
            { "--no-history", "--bench-baseline=save:main", "[gatefixture]" }))
        == 0);
    CHECK(Kept(scratch, ".history.json").empty());
    CHECK_FALSE(Kept(scratch, ".main.baseline.json").empty());
}
