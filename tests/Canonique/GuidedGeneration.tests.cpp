// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Canonique/Catch3/GuidedGeneration.hpp>
#include <Canonique/Catch3/IsolatedFilesystem.hpp>
#include <Progmasoft/Catch3/Matchers/String.hpp>
#include <Progmasoft/Catch3/Strategy/Numeric.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <Progmasoft/Runner/Files.hpp>
#include <Progmasoft/Runner/Json.hpp>
#include <Progmasoft/Runner/Options.hpp>
#include <Progmasoft/Runner/ProjectConfig.hpp>
#include <algorithm>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    namespace Guided = Canonique::Catch3;
    namespace Prop = Progmasoft::Catch3;
    namespace Runner = Progmasoft::Catch3::Runner;
    using Canonique::Catch3::IsolatedFilesystem;
    using Catch::Matchers::ContainsSubstring;
} // namespace

TEST_CASE("GenerateCoverageGuided discovers deep branches, shrinks examples, "
          "and captures failing counterexamples",
          "[canonique][guided]")
{
    const IsolatedFilesystem workspace;
    const auto dbDir = workspace.Path("db");

    Guided::GuidedGenerationOptions options;
    options.name = "deep-branch-puzzle";
    options.databasePath = dbDir.string();
    options.seed = 0x12345678ULL;
    options.maxIterations = 600;
    options.maxShrinkSteps = 120;

    // Multi-stage branch puzzle: stage 1 is easy to hit (`a >= 10`), stage 2
    // narrows on `a == 12`, and stage 3 checks `b == 5`. Coverage feedback
    // keeps sequences reaching stage 1 & 2 and mutates them to reach stage 3.
    bool sawStage3 = false;
    const auto report = Guided::GenerateCoverageGuided(
        options,
        Prop::Gen::Integers<int>(0, 20),
        Prop::Gen::Integers<int>(0, 20),
        [&](int a, int b) {
            if (CATCH3_COVERAGE_BRANCH(a >= 10))
            {
                if (CATCH3_COVERAGE_BRANCH(a == 12))
                {
                    if (CATCH3_COVERAGE_BRANCH(b == 5))
                    {
                        CATCH3_COVERAGE_POINT();
                        sawStage3 = true;
                    }
                }
            }
            return true;
        });

    REQUIRE(report.Succeeded());
    CHECK(report.iterationsRun > 0);
    CHECK(report.uniqueCoveragePoints >= 5);
    CHECK(sawStage3);
    REQUIRE_FALSE(report.examples.empty());
    CHECK(report.tokensPersisted > 0);
    CHECK(std::any_of(report.examples.begin(),
                      report.examples.end(),
                      [](const Guided::GeneratedExample &ex) {
                          return ex.origin == Guided::ExampleOrigin::kCoverage
                                 && !ex.replayToken.empty()
                                 && !ex.newCoveragePoints.empty();
                      }));

    // Verify failing counterexamples are captured, shrunk, and written to
    // PropertyEngine's failing example database (<hash>.txt) so ForAll replays
    // them on the very first trial.
    Guided::GuidedGenerationOptions failOptions;
    failOptions.name = "guided-failure-capture";
    failOptions.databasePath = dbDir.string();
    failOptions.seed = 0xABCDEF01ULL;
    failOptions.maxIterations = 200;

    const auto failReport = Guided::GenerateCoverageGuided(
        failOptions,
        Prop::Gen::Integers<int>(0, 50),
        [](int x) {
            if (CATCH3_COVERAGE_BRANCH(x >= 10))
            {
                CATCH3_PROPERTY_ASSERT(x < 15);
            }
        });

    REQUIRE(failReport.Succeeded());
    const auto failIt
        = std::find_if(failReport.examples.begin(),
                       failReport.examples.end(),
                       [](const Guided::GeneratedExample &ex) {
                           return ex.origin == Guided::ExampleOrigin::kFailure;
                       });
    REQUIRE(failIt != failReport.examples.end());
    CHECK(failIt->inputDescription == "15");

    // Replaying the stored replay token via ForAll reproduces the exact failure
    // in 1 trial without running the generator.
    Prop::PropertyOptions replayOpts;
    replayOpts.Replay = failIt->replayToken;
    const auto replayed
        = Prop::ForAll(replayOpts, Prop::Gen::Integers<int>(0, 50), [](int x) {
              CATCH3_PROPERTY_ASSERT(x < 15);
          });
    CHECK_FALSE(replayed.Succeeded());
    CHECK(replayed.TrialsRun == 1);
    REQUIRE(replayed.Failure.has_value());
    CHECK(replayed.Failure->Counterexample == "15");
}

TEST_CASE("GenerateMutationGuided finds minimal inputs distinguishing "
          "surviving mutants from the original function",
          "[canonique][guided]")
{
    const IsolatedFilesystem workspace;
    const auto dbDir = workspace.Path("mut-db");

    const auto original = [](int x, int y) {
        if (CATCH3_COVERAGE_BRANCH(x >= 0))
        {
            return x + y + 1;
        }
        return y - x;
    };

    using Fn = std::function<int(int, int)>;
    const std::vector<Guided::MutantVariant<Fn>> mutants = {
        { "m1",
          "boundary flip '>=' -> '>'",
          [](int x, int y) {
              if (x > 0)
              {
                  return x + y + 1;
              }
              return y - x;
          } },
        { "m2",
          "arithmetic flip '+' -> '-'",
          [](int x, int y) {
              if (x >= 0)
              {
                  return x - y + 1;
              }
              return y - x;
          } },
    };

    Guided::GuidedGenerationOptions options;
    options.name = "calc-mutants";
    options.databasePath = dbDir.string();
    options.seed = 0x55AA1234ULL;
    options.maxIterations = 300;
    options.maxShrinkSteps = 120;

    const auto report
        = Guided::GenerateMutationGuided(options,
                                         original,
                                         mutants,
                                         Prop::Gen::Integers<int>(-10, 10),
                                         Prop::Gen::Integers<int>(-10, 10));

    REQUIRE(report.Succeeded());
    CHECK(report.mutantsTested == 2);
    CHECK(report.mutantsDistinguished == 2);
    REQUIRE(report.examples.size() == 2);

    const auto findMutant = [&](std::string_view id) {
        return std::find_if(report.examples.begin(),
                            report.examples.end(),
                            [id](const Guided::GeneratedExample &ex) {
                                return ex.mutantId == id;
                            });
    };
    const auto m1 = findMutant("m1");
    const auto m2 = findMutant("m2");
    REQUIRE(m1 != report.examples.end());
    REQUIRE(m2 != report.examples.end());
    CHECK(m1->origin == Guided::ExampleOrigin::kMutation);
    CHECK(m2->origin == Guided::ExampleOrigin::kMutation);
    CHECK_FALSE(m1->replayToken.empty());
    CHECK_FALSE(m2->replayToken.empty());

    // Confirm the stored token for m1 really distinguishes original vs m1 when
    // replayed standalone via ForAll.
    Prop::PropertyOptions replayOpts;
    replayOpts.Replay = m1->replayToken;
    const auto verifyM1
        = Prop::ForAll(replayOpts,
                       Prop::Gen::Integers<int>(-10, 10),
                       Prop::Gen::Integers<int>(-10, 10),
                       [&](int x, int y) {
                           return original(x, y) == mutants[0].fn(x, y);
                       });
    CHECK_FALSE(verifyM1.Succeeded());

    // Second run with the same database seeds from history and immediately
    // distinguishes both mutants in 0 new exploration iterations!
    Guided::GuidedGenerationOptions secondRun = options;
    secondRun.maxIterations = 10;
    const auto incremental
        = Guided::GenerateMutationGuided(secondRun,
                                         original,
                                         mutants,
                                         Prop::Gen::Integers<int>(-10, 10),
                                         Prop::Gen::Integers<int>(-10, 10));
    REQUIRE(incremental.Succeeded());
    CHECK(incremental.historySeedsLoaded >= 2);
    CHECK(incremental.mutantsDistinguished == 2);
    CHECK(incremental.iterationsRun == 0);
}

TEST_CASE("Guided generation supports incremental history seeding, external "
          "coverage collectors, standalone C++ output, and JSON/CLI wiring",
          "[canonique][guided]")
{
    const IsolatedFilesystem workspace;
    const auto dbDir = workspace.Path("incremental-db");
    const auto outCpp = workspace.Path("generated/Regression.tests.cpp");

    // External coverage collector integration.
    std::uint64_t syntheticEdge = 0;
    Guided::GuidedGenerationOptions run1Opts;
    run1Opts.name = "external-cov-target";
    run1Opts.databasePath = dbDir.string();
    run1Opts.seed = 77;
    run1Opts.maxIterations = 40;
    run1Opts.externalCoverageCollector = [&]() -> std::vector<std::uint64_t> {
        return { syntheticEdge };
    };

    const auto run1 = Guided::GenerateCoverageGuided(
        run1Opts,
        Prop::Gen::Integers<int>(0, 10),
        [&](int v) {
            syntheticEdge = static_cast<std::uint64_t>(v % 3 + 100);
            return true;
        });
    REQUIRE(run1.Succeeded());
    CHECK(run1.uniqueCoveragePoints == 3);
    CHECK(run1.tokensPersisted == 3);

    // Run 2 loads Run 1's persisted corpus tokens incrementally and emits a
    // standalone C++ TEST_CASE file.
    Guided::GuidedGenerationOptions run2Opts = run1Opts;
    run2Opts.maxIterations = 15;
    run2Opts.outputTestFile = outCpp;
    run2Opts.testTag = "[guided][regression]";
    run2Opts.helperInclude = "MyHelper.hpp";
    run2Opts.replayExpression = "ReplayTarget({TOKEN});";

    const auto run2 = Guided::GenerateCoverageGuided(
        run2Opts,
        Prop::Gen::Integers<int>(0, 10),
        [&](int v) {
            syntheticEdge = static_cast<std::uint64_t>(v % 3 + 100);
            return true;
        });
    REQUIRE(run2.Succeeded());
    CHECK(run2.historySeedsLoaded == 3);
    CHECK(run2.uniqueCoveragePoints == 3);

    auto emitted = Runner::ReadFile(outCpp);
    REQUIRE(emitted);
    CHECK_THAT(*emitted, ContainsSubstring("#include <MyHelper.hpp>"));
    CHECK_THAT(*emitted, ContainsSubstring("TEST_CASE(\"external-cov-target"));
    CHECK_THAT(*emitted, ContainsSubstring("\"[guided][regression]\""));
    CHECK_THAT(*emitted, ContainsSubstring("ReplayTarget(\"c3."));

    // Summary & JSON report validation.
    const std::string summary = Guided::FormatGuidedGenerationSummary(run2);
    CHECK_THAT(summary, ContainsSubstring("Guided test generation"));
    CHECK_THAT(summary, ContainsSubstring("history seed(s)"));

    const auto json
        = Runner::ParseJson(Guided::FormatGuidedGenerationJson(run2));
    REQUIRE(json);
    CHECK((*json)["format"].AsString() == "catch3-guided-generation");
    CHECK((*json)["version"].AsInteger() == 1);
    CHECK((*json)["summary"]["historySeedsLoaded"].AsInteger() == 3);
    CHECK((*json)["summary"]["uniqueCoveragePoints"].AsInteger() == 3);

    // CLI & catch3.json parsing for --property-database.
    auto cliParsed
        = Runner::ParseOptions({ "--property-database=custom/prop-db" });
    REQUIRE(cliParsed);
    CHECK(cliParsed->propertyDatabase == "custom/prop-db");
    CHECK_FALSE(Runner::ParseOptions({ "--property-database=" }));
    CHECK_THAT(Runner::HelpText("tests"),
               ContainsSubstring("--property-database=DIRECTORY"));

    const auto cfgDir = workspace.CreateDirectory("proj");
    const auto cfgFile = workspace.WriteFile(
        "proj/catch3.json",
        R"({"version": 1, "property-database": ".catch3/prop-db"})");
    auto cfgParsed
        = Runner::ParseCommandLine({ "--config=" + cfgFile.string() }, cfgDir);
    REQUIRE(cfgParsed);
    CHECK(std::filesystem::path{ cfgParsed->propertyDatabase }
          == (cfgDir / ".catch3/prop-db").lexically_normal());
}

TEST_CASE("Guided generation enforces executable replay expressions, "
          "distinguishes differing exceptions, persists mutation coverage "
          "corpus, preserves coverage lost during failure shrinking, and "
          "reports generator/discard errors",
          "[canonique][guided]")
{
    const IsolatedFilesystem workspace;

    // 1. Missing replayExpression is rejected by WriteGeneratedTestFile and
    //    never renders a silently passing REQUIRE in RenderGeneratedTestFile.
    Guided::GuidedGenerationOptions emptyExprOpts;
    emptyExprOpts.name = "missing-replay-expr";
    Guided::GuidedGenerationReport sampleReport;
    sampleReport.name = emptyExprOpts.name;
    sampleReport.examples.push_back(Guided::GeneratedExample{
        "g1",
        Guided::ExampleOrigin::kFailure,
        "assertion failed",
        "c3.10.01",
        "42",
        {},
        {},
        0,
    });
    const std::string rendered
        = Guided::RenderGeneratedTestFile(sampleReport, emptyExprOpts);
    CHECK_THAT(rendered, ContainsSubstring("FAIL("));
    CHECK_THAT(rendered, !ContainsSubstring("REQUIRE(options.Replay"));

    std::string writeError;
    CHECK_FALSE(Guided::WriteGeneratedTestFile(workspace.Path("bad.tests.cpp"),
                                               sampleReport,
                                               emptyExprOpts,
                                               writeError));
    CHECK_THAT(writeError, ContainsSubstring("replayExpression"));

    // A replayExpression without {TOKEN} is also rejected so generated tests
    // cannot ignore their recorded inputs.
    Guided::GuidedGenerationOptions missingPlaceholderOpts = emptyExprOpts;
    missingPlaceholderOpts.replayExpression = "ReplayWithoutToken();";
    writeError.clear();
    CHECK_FALSE(Guided::WriteGeneratedTestFile(workspace.Path("bad2.tests.cpp"),
                                               sampleReport,
                                               missingPlaceholderOpts,
                                               writeError));
    CHECK_THAT(writeError, ContainsSubstring("{TOKEN}"));
    CHECK_THAT(
        Guided::RenderGeneratedTestFile(sampleReport, missingPlaceholderOpts),
        ContainsSubstring("FAIL("));

    // Existing regression output files are preserved when generation fails or
    // produces zero examples.
    const auto existingOut
        = workspace.WriteFile("existing-regression.tests.cpp",
                              "// sentinel-regression-file\n");
    Guided::GuidedGenerationOptions zeroExampleOpts;
    zeroExampleOpts.name = "zero-examples";
    zeroExampleOpts.maxIterations = 5;
    zeroExampleOpts.outputTestFile = existingOut;
    zeroExampleOpts.replayExpression = "Replay({TOKEN});";
    const auto zeroExampleReport
        = Guided::GenerateCoverageGuided(zeroExampleOpts,
                                         Prop::Gen::Integers<int>(0, 5),
                                         [](int) {
                                             return true;
                                         });
    REQUIRE(zeroExampleReport.Succeeded());
    CHECK(zeroExampleReport.examples.empty());
    const auto afterZero = Runner::ReadFile(existingOut);
    REQUIRE(afterZero);
    CHECK(*afterZero == "// sentinel-regression-file\n");

    Guided::GuidedGenerationOptions failingRunOpts = zeroExampleOpts;
    failingRunOpts.name = "failing-preserves-file";
    const auto failingRunReport = Guided::GenerateCoverageGuided(
        failingRunOpts,
        Prop::Gen::Integers<int>(0, 5).Map([](int) -> int {
            throw std::runtime_error("gen-boom");
        }),
        [](int) {
            return true;
        });
    CHECK_FALSE(failingRunReport.Succeeded());
    const auto afterFail = Runner::ReadFile(existingOut);
    REQUIRE(afterFail);
    CHECK(*afterFail == "// sentinel-regression-file\n");

    // Generator error during coverage-history replay is propagated rather than
    // silently skipped.
    const auto historyErrDb = workspace.Path("history-err-db");
    std::string seedErr;
    REQUIRE(Guided::SaveGuidedCorpusTokens(historyErrDb,
                                           "history-err-target",
                                           { "c3.10.01" },
                                           seedErr));
    Guided::GuidedGenerationOptions historyErrOpts;
    historyErrOpts.name = "history-err-target";
    historyErrOpts.databasePath = historyErrDb.string();
    historyErrOpts.maxIterations = 5;
    const auto historyErrReport = Guided::GenerateCoverageGuided(
        historyErrOpts,
        Prop::Gen::Integers<int>(0, 5).Map([](int) -> int {
            throw std::runtime_error("history-gen-boom");
        }),
        [](int) {
            return true;
        });
    CHECK_FALSE(historyErrReport.Succeeded());
    REQUIRE_FALSE(historyErrReport.errors.empty());
    CHECK_THAT(historyErrReport.errors.front(),
               ContainsSubstring("history-gen-boom"));

    // Unreadable/non-regular existing corpus path aborts SaveGuidedCorpusTokens
    // instead of treating the file as empty and clobbering it.
    const auto corruptDb = workspace.Path("corrupt-db");
    REQUIRE(Guided::SaveGuidedCorpusTokens(corruptDb,
                                           "corrupt-target",
                                           { "c3.10.01" },
                                           seedErr));
    std::filesystem::path corpusFile;
    for (const auto &entry : std::filesystem::directory_iterator(corruptDb))
    {
        if (entry.path().filename().string().find(".corpus.txt")
            != std::string::npos)
        {
            corpusFile = entry.path();
            break;
        }
    }
    REQUIRE_FALSE(corpusFile.empty());
    std::filesystem::remove(corpusFile);
    std::filesystem::create_directory(corpusFile);
    std::string corruptErr;
    CHECK_FALSE(Guided::SaveGuidedCorpusTokens(corruptDb,
                                               "corrupt-target",
                                               { "c3.10.02" },
                                               corruptErr));
    CHECK_THAT(corruptErr, ContainsSubstring("not a regular file"));
    CHECK(std::filesystem::is_directory(corpusFile));

    // 2. Mutation-guided generation distinguishes mutants that throw a
    //    different exception type or message AND persists non-distinguishing
    //    coverage-discovering inputs into the corpus database.
    const auto exDbDir = workspace.Path("ex-mut-db");
    using ExFn = std::function<int(int)>;
    const auto exOriginal = [](int x) -> int {
        if (CATCH3_COVERAGE_BRANCH(x > 0))
        {
            throw std::invalid_argument("negative-not-allowed");
        }
        return x;
    };
    const std::vector<Guided::MutantVariant<ExFn>> exMutants = {
        { "m-type",
          "different exception type",
          [](int x) -> int {
              if (x > 0)
              {
                  throw std::out_of_range("negative-not-allowed");
              }
              return x;
          } },
        { "m-msg",
          "different exception message",
          [](int x) -> int {
              if (x > 0)
              {
                  throw std::invalid_argument("different-message");
              }
              return x;
          } },
        { "m-equiv",
          "equivalent mutant to exercise non-distinguishing corpus persistence",
          [](int x) -> int {
              if (x > 0)
              {
                  throw std::invalid_argument("negative-not-allowed");
              }
              return x;
          } },
    };
    Guided::GuidedGenerationOptions exOpts;
    exOpts.name = "exception-mutants";
    exOpts.databasePath = exDbDir.string();
    exOpts.seed = 0x4242ULL;
    exOpts.maxIterations = 40;
    const auto exReport
        = Guided::GenerateMutationGuided(exOpts,
                                         exOriginal,
                                         exMutants,
                                         Prop::Gen::Integers<int>(-5, 5));
    REQUIRE(exReport.Succeeded());
    CHECK(exReport.mutantsDistinguished == 2);
    CHECK(exReport.tokensPersisted >= 2);
    CHECK_FALSE(Guided::LoadGuidedCorpusTokens(exDbDir, exOpts.name).empty());

    // 3. Failure shrinking updates knownCoverage from the minimized failure and
    //    retains a separate coverage example for coverage points dropped during
    //    shrinking.
    Guided::GuidedGenerationOptions shrinkCovOpts;
    shrinkCovOpts.name = "shrink-lost-coverage";
    shrinkCovOpts.seed = 0x7777ULL;
    shrinkCovOpts.maxIterations = 80;
    shrinkCovOpts.maxShrinkSteps = 120;
    const auto shrinkCovReport
        = Guided::GenerateCoverageGuided(shrinkCovOpts,
                                         Prop::Gen::Integers<int>(10, 40),
                                         [](int x) {
                                             if (x > 25)
                                             {
                                                 CATCH3_COVERAGE_POINT();
                                             }
                                             CATCH3_PROPERTY_ASSERT(x < 10);
                                         });
    REQUIRE(shrinkCovReport.Succeeded());
    const bool hasShrunkFailure
        = std::any_of(shrinkCovReport.examples.begin(),
                      shrinkCovReport.examples.end(),
                      [](const Guided::GeneratedExample &ex) {
                          return ex.origin == Guided::ExampleOrigin::kFailure
                                 && ex.inputDescription == "10";
                      });
    const bool hasRetainedCoverage
        = std::any_of(shrinkCovReport.examples.begin(),
                      shrinkCovReport.examples.end(),
                      [](const Guided::GeneratedExample &ex) {
                          return ex.origin == Guided::ExampleOrigin::kCoverage
                                 && ex.reason.find("dropped during shrinking")
                                        != std::string::npos;
                      });
    CHECK(hasShrunkFailure);
    CHECK(hasRetainedCoverage);

    // 4. Generator errors and exhausted discard budgets populate report.errors
    //    instead of reporting Succeeded() == true.
    const auto alwaysDiscard = Prop::Gen::Integers<int>(0, 10).Filter([](int) {
        return false;
    });
    Guided::GuidedGenerationOptions discardOpts;
    discardOpts.name = "discard-exhaustion";
    discardOpts.maxIterations = 5;
    discardOpts.maxDiscardRatio = 2;
    const auto discardReport = Guided::GenerateMutationGuided(
        discardOpts,
        [](int x) {
            return x;
        },
        std::vector<Guided::MutantVariant<ExFn>>{ { "m0",
                                                    "flip",
                                                    [](int x) {
                                                        return -x;
                                                    } } },
        alwaysDiscard);
    CHECK_FALSE(discardReport.Succeeded());
    REQUIRE_FALSE(discardReport.errors.empty());
    CHECK_THAT(discardReport.errors.front(),
               ContainsSubstring("discard budget exhausted"));

    const auto throwingStrategy
        = Prop::Gen::Integers<int>(0, 10).Map([](int) -> int {
              throw std::runtime_error("boom-in-generator");
          });
    Guided::GuidedGenerationOptions errOpts;
    errOpts.name = "generator-error";
    errOpts.maxIterations = 5;
    const auto errReport = Guided::GenerateMutationGuided(
        errOpts,
        [](int x) {
            return x;
        },
        std::vector<Guided::MutantVariant<ExFn>>{ { "m0",
                                                    "flip",
                                                    [](int x) {
                                                        return -x;
                                                    } } },
        throwingStrategy);
    CHECK_FALSE(errReport.Succeeded());
    REQUIRE_FALSE(errReport.errors.empty());
    CHECK_THAT(errReport.errors.front(),
               ContainsSubstring("boom-in-generator"));
}
