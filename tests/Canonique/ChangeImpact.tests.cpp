// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Canonique/Catch3/IsolatedFilesystem.hpp>
#include <Canonique/Runner/ChangeImpact.hpp>
#include <Progmasoft/Catch3/Matchers/String.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <Progmasoft/Runner/Catalog.hpp>
#include <Progmasoft/Runner/Files.hpp>
#include <Progmasoft/Runner/Git.hpp>
#include <Progmasoft/Runner/History.hpp>
#include <Progmasoft/Runner/Options.hpp>
#include <Progmasoft/Runner/Planner.hpp>
#include <Progmasoft/Runner/Process.hpp>
#include <Progmasoft/Runner/ProjectConfig.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
    namespace ChangeImpact = Canonique::Catch3::Runner;
    namespace Runner = Progmasoft::Catch3::Runner;
    using Canonique::Catch3::IsolatedFilesystem;
    using Catch::Matchers::ContainsSubstring;
    using Progmasoft::Catch3::Attempt;
    using Progmasoft::Catch3::Outcome;
    using Progmasoft::Catch3::RunResult;
    using Progmasoft::Catch3::TestResult;

    Runner::TestEntry
    MakeEntry(const std::string &name,
              const std::string &file = "tests/calc.tests.cpp",
              std::size_t line = 1)
    {
        Runner::TestEntry entry;
        entry.name = name;
        entry.file = file;
        entry.line = line;
        return entry;
    }

    std::vector<std::size_t>
    AllIndices(const Runner::Catalog &catalog)
    {
        std::vector<std::size_t> indices(catalog.Tests().size());
        for (std::size_t index = 0; index < indices.size(); ++index)
        {
            indices[index] = index;
        }
        return indices;
    }

    std::vector<std::string>
    PlannedNames(const Runner::Plan &plan)
    {
        std::vector<std::string> names;
        names.reserve(plan.tests.size());
        for (const auto &test : plan.tests)
        {
            names.push_back(test.entry->name);
        }
        return names;
    }

    const Runner::PlannedTest &
    FindPlanned(const Runner::Plan &plan, const std::string &name)
    {
        const auto found = std::find_if(plan.tests.begin(),
                                        plan.tests.end(),
                                        [&](const Runner::PlannedTest &test) {
                                            return test.entry->name == name;
                                        });
        REQUIRE(found != plan.tests.end());
        return *found;
    }

    struct HistoryItem final
    {
        std::string name;
        Outcome outcome = Outcome::kPassed;
        std::int64_t microseconds = 100000;
    };

    Runner::History
    CommitHistory(const std::filesystem::path &file,
                  const std::vector<HistoryItem> &items)
    {
        RunResult run;
        for (const auto &item : items)
        {
            TestResult test;
            test.id = item.name;
            test.name = item.name;
            test.outcome = item.outcome;
            Attempt attempt;
            attempt.outcome = item.outcome;
            attempt.durationMicroseconds = item.microseconds;
            test.attempts.push_back(attempt);
            run.tests.push_back(std::move(test));
        }
        auto committed = Runner::History::Commit(file, run, {}, {}, {});
        INFO((committed ? std::string{} : committed.GetError().Message()));
        REQUIRE(committed);
        return *committed;
    }

    bool
    RunGit(const std::filesystem::path &directory,
           std::vector<std::string> arguments)
    {
        Runner::ChildOptions options;
        options.arguments.emplace_back("git");
        options.arguments.insert(options.arguments.end(),
                                 arguments.begin(),
                                 arguments.end());
        options.workingDirectory = directory;
        options.searchPath = true;
        auto result = Runner::RunAndCapture(options);
        return result && result->status.Succeeded();
    }

    std::filesystem::path
    ResolveFixturePath(const std::string &path)
    {
        std::error_code error;
        if (std::filesystem::exists(path, error))
        {
            return std::filesystem::absolute(path, error);
        }
        for (const char *variable : { "RUNFILES_DIR", "TEST_SRCDIR" })
        {
            const auto directory = Runner::ReadEnvironment(variable);
            if (!directory.empty())
            {
                const auto candidate
                    = std::filesystem::path{ directory } / "_main" / path;
                if (std::filesystem::exists(candidate, error))
                {
                    return candidate;
                }
            }
        }
        return std::filesystem::path{ path };
    }

    std::size_t
    FindMarkedLine(const std::filesystem::path &file, const std::string &marker)
    {
        auto text = Runner::ReadFile(file);
        REQUIRE(text);
        std::size_t line = 1;
        std::size_t start = 0;
        const std::string needle = "// coverage: " + marker;
        while (start < text->size())
        {
            auto end = text->find('\n', start);
            if (end == std::string::npos)
            {
                end = text->size();
            }
            if (text->substr(start, end - start).find(needle)
                != std::string::npos)
            {
                return line;
            }
            start = end + 1;
            ++line;
        }
        FAIL("marker '" << needle << "' not found in " << file.string());
        return 0;
    }
} // namespace

TEST_CASE("Unified diff parsing extracts changed, inserted, deleted and binary "
          "file hunks",
          "[canonique][runner][change-impact]")
{
    const std::filesystem::path root = "/repo";
    const std::string diff
        = "diff --git a/src/calc.cpp b/src/calc.cpp\r\n"
          "index 1111111..2222222 100644\r\n"
          "--- a/src/calc.cpp\r\n"
          "+++ b/src/calc.cpp\r\n"
          "@@ -12 +12 @@ int AddOne(int v)\r\n"
          "-    return v + 1;\r\n"
          "+    return v + 2;\r\n"
          "@@ -30,0 +31,2 @@ void Extra()\r\n"
          "+    int x = 1;\r\n"
          "+    int y = 2;\r\n"
          "@@ -50,2 +51,0 @@ void Old()\r\n"
          "-    foo();\r\n"
          "-    bar();\r\n"
          "diff --git a/src/removed.cpp b/src/removed.cpp\n"
          "--- a/src/removed.cpp\n"
          "+++ /dev/null\n"
          "@@ -4,2 +0,0 @@\n"
          "-line4\n"
          "-line5\n"
          "diff --git a/assets/table.bin b/assets/table.bin\n"
          "Binary files a/assets/table.bin and b/assets/table.bin differ\n"
          "diff --git \"a/dir/my file.cpp\" \"b/dir/my file.cpp\"\n"
          "--- \"a/dir/my file.cpp\"\n"
          "+++ \"b/dir/my file.cpp\"\n"
          "@@ -7,2 +7,2 @@\n"
          "-a\n"
          "-b\n"
          "+c\n"
          "+d\n";

    const auto parsed = ChangeImpact::ParseUnifiedDiff(diff, root);
    REQUIRE(parsed.size() == 4);

    CHECK(parsed[0].file == root / "src/calc.cpp");
    CHECK_FALSE(parsed[0].wholeFile);
    CHECK(parsed[0].oldLines == std::vector<std::size_t>{ 12, 30, 31, 50, 51 });
    CHECK(parsed[0].newLines == std::vector<std::size_t>{ 12, 31, 32, 51, 52 });

    CHECK(parsed[1].file == root / "src/removed.cpp");
    CHECK_FALSE(parsed[1].wholeFile);
    CHECK(parsed[1].oldLines == std::vector<std::size_t>{ 4, 5 });

    CHECK(parsed[2].file == root / "assets/table.bin");
    CHECK(parsed[2].wholeFile);

    CHECK(parsed[3].file == root / "dir/my file.cpp");
    CHECK(parsed[3].oldLines == std::vector<std::size_t>{ 7, 8 });
    CHECK(parsed[3].newLines == std::vector<std::size_t>{ 7, 8 });

    SECTION("hunk body lines resembling file headers do not corrupt parsing")
    {
        const std::string tricky
            = "diff --git a/docs/guide.md b/docs/guide.md\n"
              "--- a/docs/guide.md\n"
              "+++ b/docs/guide.md\n"
              "@@ -3,2 +3,3 @@\n"
              "--- old-separator\n"
              "-diff --git a/spoof.cpp b/spoof.cpp\n"
              "+++ new-separator\n"
              "+--- another-rule\n"
              "+diff --git a/fake.cpp b/fake.cpp\n";
        const auto trickyParsed = ChangeImpact::ParseUnifiedDiff(tricky, root);
        REQUIRE(trickyParsed.size() == 1);
        CHECK(trickyParsed.front().file == root / "docs/guide.md");
        CHECK(trickyParsed.front().oldLines
              == std::vector<std::size_t>{ 3, 4 });
        CHECK(trickyParsed.front().newLines
              == std::vector<std::size_t>{ 3, 4, 5 });
    }
}

TEST_CASE("CoverageImpactMap loads coverage.json from file or directory and "
          "rejects malformed inputs",
          "[canonique][runner][change-impact]")
{
    const IsolatedFilesystem workspace;
    const auto covDir = workspace.CreateDirectory("coverage");
    const auto covFile = covDir / "coverage.json";
    REQUIRE(Runner::WriteFileAtomically(covFile,
                                        R"({
          "version": 1,
          "format": "llvm",
          "binary": "./tests",
          "tests": [
            {
              "name": "Adds one",
              "outcome": "passed",
              "files": [
                { "file": "/repo/src/calc.cpp", "lines": [15, 12, 15] }
              ]
            },
            {
              "name": "Subtracts one",
              "outcome": "passed",
              "files": [
                { "file": "/repo/src/calc.cpp", "lines": [21] }
              ]
            }
          ]
        })"));

    auto fromFile = ChangeImpact::LoadCoverageImpactMap(covFile);
    REQUIRE(fromFile.Succeeded());
    REQUIRE(fromFile.map.Tests().size() == 2);
    const auto *adds = fromFile.map.FindTest("Adds one");
    REQUIRE(adds != nullptr);
    REQUIRE(adds->files.size() == 1);
    CHECK(adds->files.front().lines == std::vector<std::size_t>{ 12, 15 });

    auto fromDirectory = ChangeImpact::LoadCoverageImpactMap(covDir);
    REQUIRE(fromDirectory.Succeeded());
    CHECK(fromDirectory.map.FindTest("Subtracts one") != nullptr);

    SECTION("malformed inputs produce errors")
    {
        CHECK_FALSE(ChangeImpact::LoadCoverageImpactMap("").Succeeded());
        CHECK_FALSE(
            ChangeImpact::LoadCoverageImpactMap(workspace.Path("missing.json"))
                .Succeeded());

        const auto badVersion
            = workspace.WriteFile("bad-version.json",
                                  R"({"version": 2, "tests": []})");
        const auto versionResult
            = ChangeImpact::LoadCoverageImpactMap(badVersion);
        REQUIRE_FALSE(versionResult.Succeeded());
        CHECK_THAT(versionResult.error, ContainsSubstring("\"version\": 1"));

        const auto badLine = workspace.WriteFile(
            "bad-line.json",
            R"({"version": 1, "tests": [{"name": "t", "files": [{"file": "a.cpp", "lines": [0]}]}]})");
        CHECK_FALSE(ChangeImpact::LoadCoverageImpactMap(badLine).Succeeded());
    }
}

TEST_CASE("EvaluateTestImpact matches covered lines, insertion anchors and "
          "whole-file changes",
          "[canonique][runner][change-impact]")
{
    ChangeImpact::TestCoverageEntry test;
    test.name = "Adds one";
    test.files.push_back({ "src/calc.cpp", { 12, 15, 16 } });
    test.files.push_back({ "src/util.cpp", { 40 } });

    SECTION("hit on modified line matches and formats reason")
    {
        ChangeImpact::ChangedFileLines edit;
        edit.file = "/repo/src/calc.cpp";
        edit.oldLines = { 15, 16 };
        edit.newLines = { 15, 16 };

        const auto match = ChangeImpact::EvaluateTestImpact(test, { edit });
        CHECK(match.Impacted());
        CHECK(match.changedLinesHit == 2);
        CHECK(match.changedFilesHit == 1);
        CHECK_FALSE(match.wholeFileFallback);
        CHECK(ChangeImpact::FormatImpactReason(match)
              == "covers 2 changed line(s) in calc.cpp");
    }

    SECTION("edit on untouched lines does not match")
    {
        ChangeImpact::ChangedFileLines edit;
        edit.file = "/repo/src/calc.cpp";
        edit.oldLines = { 21, 22 };
        edit.newLines = { 21, 22 };

        const auto match = ChangeImpact::EvaluateTestImpact(test, { edit });
        CHECK_FALSE(match.Impacted());
        CHECK(ChangeImpact::FormatImpactReason(match).empty());
    }

    SECTION("whole-file change matches any test covering that file")
    {
        ChangeImpact::ChangedFileLines untracked;
        untracked.file = "/repo/src/util.cpp";
        untracked.wholeFile = true;

        const auto match
            = ChangeImpact::EvaluateTestImpact(test, { untracked });
        CHECK(match.Impacted());
        CHECK(match.wholeFileFallback);
        CHECK(ChangeImpact::FormatImpactReason(match)
              == "covers changed file util.cpp");
    }
}

TEST_CASE("--coverage-map parses on CLI and resolves relative paths in "
          "catch3.json",
          "[canonique][runner][change-impact]")
{
    auto parsed = Runner::ParseOptions(
        { "--coverage-map=build/coverage/coverage.json", "--select=changed" });
    REQUIRE(parsed);
    CHECK(parsed->coverageMap == "build/coverage/coverage.json");
    CHECK(parsed->selection == Runner::Selection::kChanged);

    auto empty = Runner::ParseOptions({ "--coverage-map=" });
    REQUIRE_FALSE(empty);
    CHECK_THAT(empty.GetError().Message(), ContainsSubstring("--coverage-map"));
    CHECK_THAT(Runner::HelpText("tests"), ContainsSubstring("--coverage-map"));

    const IsolatedFilesystem workspace;
    const auto configDir = workspace.CreateDirectory("project");
    const auto configFile = workspace.WriteFile(
        "project/catch3.json",
        R"({"version": 1, "coverage-map": "out/coverage", "select": "changed"})");
    auto combined
        = Runner::ParseCommandLine({ "--config=" + configFile.string() },
                                   configDir);
    REQUIRE(combined);
    CHECK(std::filesystem::path{ combined->coverageMap }
          == (configDir / "out/coverage").lexically_normal());
    CHECK(combined->selection == Runner::Selection::kChanged);
}

TEST_CASE("Planner selects tests by per-test coverage of Git changes and "
          "always reports the selection",
          "[canonique][runner][change-impact]")
{
    auto dependent = MakeEntry("Uses helper", "tests/suite.cpp", 60);
    dependent.dependsOn = { "Setup" };
    const auto catalog = Runner::Catalog::FromEntries(
        { MakeEntry("Adds one", "tests/suite.cpp", 10),
          MakeEntry("Subtracts one", "tests/suite.cpp", 30),
          MakeEntry("Setup", "tests/setup.cpp", 5),
          dependent,
          MakeEntry("Brand new", "tests/suite.cpp", 90) });

    ChangeImpact::CoverageImpactMap coverageMap;
    coverageMap.AddTest({ "Adds one",
                          { { "/repo/src/calc.cpp", { 12, 15 } },
                            { "/repo/tests/suite.cpp", { 11, 12 } } } });
    coverageMap.AddTest({ "Subtracts one",
                          { { "/repo/src/calc.cpp", { 21, 22 } },
                            { "/repo/tests/suite.cpp", { 31, 32 } } } });
    coverageMap.AddTest({ "Setup", { { "/repo/tests/setup.cpp", { 6 } } } });
    coverageMap.AddTest({ "Uses helper",
                          { { "/repo/src/helper.cpp", { 8 } },
                            { "/repo/tests/suite.cpp", { 61 } } } });
    // "Brand new" is intentionally absent from coverageMap.

    Runner::Changes changes;
    changes.root = "/repo";
    changes.files = { "/repo/src/calc.cpp", "/repo/tests/suite.cpp" };
    changes.lineChanges = ChangeImpact::ParseUnifiedDiff(
        "diff --git a/src/calc.cpp b/src/calc.cpp\n"
        "--- a/src/calc.cpp\n"
        "+++ b/src/calc.cpp\n"
        "@@ -15 +15 @@\n"
        "-return value + 1;\n"
        "+return value + 2;\n"
        "diff --git a/tests/suite.cpp b/tests/suite.cpp\n"
        "--- a/tests/suite.cpp\n"
        "+++ b/tests/suite.cpp\n"
        "@@ -89,0 +90,3 @@\n"
        "+TEST_CASE(\"Brand new\") {}\n",
        changes.root);

    Runner::PlanInputs inputs;
    inputs.catalog = &catalog;
    inputs.matched = AllIndices(catalog);
    inputs.changes = &changes;
    inputs.coverageMap = &coverageMap;

    SECTION("--select=changed selects covering tests and new tests in changed "
            "files without selecting untouched siblings")
    {
        Runner::Options options;
        options.selection = Runner::Selection::kChanged;
        options.order = Runner::Order::kDeclared;

        auto plan = Runner::MakePlan(options, inputs);
        REQUIRE(plan);
        CHECK(PlannedNames(*plan)
              == std::vector<std::string>{ "Adds one", "Brand new" });
        CHECK(FindPlanned(*plan, "Adds one").selectionReason
              == "covers 1 changed line(s) in calc.cpp");
        CHECK(FindPlanned(*plan, "Brand new").selectionReason
              == "its source file changed");
        REQUIRE(plan->notes.size() == 1);
        CHECK_THAT(plan->notes.front(), ContainsSubstring("selected 2 of 5"));
        CHECK_THAT(plan->notes.front(),
                   ContainsSubstring("1 covering changed lines"));
        CHECK_THAT(plan->notes.front(), ContainsSubstring("--select=all"));
    }

    SECTION("dependencies of a coverage-impacted test come along and are "
            "reported")
    {
        changes.files = { "/repo/src/helper.cpp" };
        changes.lineChanges = ChangeImpact::ParseUnifiedDiff(
            "diff --git a/src/helper.cpp b/src/helper.cpp\n"
            "--- a/src/helper.cpp\n"
            "+++ b/src/helper.cpp\n"
            "@@ -8 +8 @@\n"
            "-old\n"
            "+new\n",
            changes.root);

        Runner::Options options;
        options.selection = Runner::Selection::kChanged;
        options.order = Runner::Order::kDeclared;

        auto plan = Runner::MakePlan(options, inputs);
        REQUIRE(plan);
        CHECK(PlannedNames(*plan)
              == std::vector<std::string>{ "Setup", "Uses helper" });
        CHECK(FindPlanned(*plan, "Setup").selectionReason
              == "needed by 'Uses helper'");
        REQUIRE(plan->notes.size() == 1);
        CHECK_THAT(plan->notes.front(), ContainsSubstring("1 as dependencies"));
    }

    SECTION("--select=all runs the full suite and reports prioritization")
    {
        Runner::Options options;
        options.selection = Runner::Selection::kAll;
        options.order = Runner::Order::kPriority;

        auto plan = Runner::MakePlan(options, inputs);
        REQUIRE(plan);
        CHECK(plan->tests.size() == 5);
        REQUIRE(plan->notes.size() == 1);
        CHECK_THAT(plan->notes.front(),
                   ContainsSubstring("prioritized 2 of 5"));
    }

    SECTION("coverage entries without covered lines fall back to source-file "
            "matching")
    {
        ChangeImpact::CoverageImpactMap emptyEntryMap = coverageMap;
        emptyEntryMap.AddTest({ "Brand new", {} });
        inputs.coverageMap = &emptyEntryMap;

        Runner::Options options;
        options.selection = Runner::Selection::kChanged;
        options.order = Runner::Order::kDeclared;

        auto plan = Runner::MakePlan(options, inputs);
        REQUIRE(plan);
        CHECK(PlannedNames(*plan)
              == std::vector<std::string>{ "Adds one", "Brand new" });
        CHECK(FindPlanned(*plan, "Brand new").selectionReason
              == "its source file changed");
    }

    SECTION("without a coverage map selection uses source-file matching as "
            "before")
    {
        inputs.coverageMap = nullptr;

        Runner::Options options;
        options.selection = Runner::Selection::kChanged;
        options.order = Runner::Order::kDeclared;

        auto plan = Runner::MakePlan(options, inputs);
        REQUIRE(plan);
        CHECK(PlannedNames(*plan)
              == std::vector<std::string>{ "Adds one",
                                           "Subtracts one",
                                           "Setup",
                                           "Uses helper",
                                           "Brand new" });
        CHECK(FindPlanned(*plan, "Adds one").selectionReason
              == "its source file changed");
        REQUIRE(plan->notes.size() == 1);
        CHECK_THAT(plan->notes.front(),
                   ContainsSubstring("4 in changed source file(s)"));
        CHECK_THAT(plan->notes.front(), ContainsSubstring("--select=all"));
    }
}

TEST_CASE("Priority order combines failure history, duration and coverage of "
          "the change",
          "[canonique][runner][change-impact]")
{
    const IsolatedFilesystem workspace;
    const auto historyFile
        = Runner::HistoryFile(workspace.Root(), "impact-priority");
    const auto catalog = Runner::Catalog::FromEntries(
        { MakeEntry("untouched slow"),
          MakeEntry("impacted slow pass"),
          MakeEntry("impacted fast pass 1 line"),
          MakeEntry("impacted fast pass 6 lines"),
          MakeEntry("impacted fast recent failure") });
    const auto history = CommitHistory(
        historyFile,
        { { "untouched slow", Outcome::kPassed, 4000000 },
          { "impacted slow pass", Outcome::kPassed, 2000000 },
          { "impacted fast pass 1 line", Outcome::kPassed, 100000 },
          { "impacted fast pass 6 lines", Outcome::kPassed, 100000 },
          { "impacted fast recent failure", Outcome::kFailed, 100000 } });

    ChangeImpact::CoverageImpactMap coverageMap;
    coverageMap.AddTest(
        { "untouched slow", { { "/repo/src/other.cpp", { 5 } } } });
    coverageMap.AddTest(
        { "impacted slow pass", { { "/repo/src/calc.cpp", { 10 } } } });
    coverageMap.AddTest(
        { "impacted fast pass 1 line", { { "/repo/src/calc.cpp", { 10 } } } });
    coverageMap.AddTest(
        { "impacted fast pass 6 lines",
          { { "/repo/src/calc.cpp", { 10, 11, 12, 13, 14, 15 } } } });
    coverageMap.AddTest({ "impacted fast recent failure",
                          { { "/repo/src/calc.cpp", { 10 } } } });

    Runner::Changes changes;
    changes.root = "/repo";
    changes.files = { "/repo/src/calc.cpp" };
    changes.lineChanges = ChangeImpact::ParseUnifiedDiff(
        "diff --git a/src/calc.cpp b/src/calc.cpp\n"
        "--- a/src/calc.cpp\n"
        "+++ b/src/calc.cpp\n"
        "@@ -10,6 +10,6 @@\n"
        "-a\n-b\n-c\n-d\n-e\n-f\n"
        "+A\n+B\n+C\n+D\n+E\n+F\n",
        changes.root);

    Runner::PlanInputs inputs;
    inputs.catalog = &catalog;
    inputs.matched = AllIndices(catalog);
    inputs.history = &history;
    inputs.changes = &changes;
    inputs.coverageMap = &coverageMap;

    Runner::Options options;
    options.selection = Runner::Selection::kAll;
    options.order = Runner::Order::kPriority;

    auto plan = Runner::MakePlan(options, inputs);
    REQUIRE(plan);
    CHECK(PlannedNames(*plan)
          == std::vector<std::string>{ "impacted fast recent failure",
                                       "impacted fast pass 6 lines",
                                       "impacted fast pass 1 line",
                                       "impacted slow pass",
                                       "untouched slow" });
}

TEST_CASE("Git::ReadChanges populates per-line diff hunks and untracked files "
          "in a real Git repository",
          "[canonique][runner][change-impact]")
{
    const IsolatedFilesystem workspace;
    const auto &repo = workspace.Root();
    if (!RunGit(repo, { "init" }))
    {
        SKIP("git is not available on PATH");
    }
    REQUIRE(RunGit(repo, { "config", "user.name", "Catch3 Test" }));
    REQUIRE(RunGit(repo, { "config", "user.email", "test@canonique.co" }));

    (void)workspace.WriteFile("calc.cpp",
                              "int a() {\n"
                              "    return 1;\n"
                              "}\n"
                              "int b() {\n"
                              "    return 2;\n"
                              "}\n");
    REQUIRE(RunGit(repo, { "add", "calc.cpp" }));
    REQUIRE(RunGit(repo, { "commit", "-m", "initial" }));

    // Edit only line 2 and add an untracked file.
    (void)workspace.WriteFile("calc.cpp",
                              "int a() {\n"
                              "    return 10;\n"
                              "}\n"
                              "int b() {\n"
                              "    return 2;\n"
                              "}\n");
    (void)workspace.WriteFile("notes.cpp", "int c() { return 3; }\n");

    auto changes = Runner::ReadChanges(repo, "HEAD");
    REQUIRE(changes);
    REQUIRE(changes->lineChanges.size() == 2);

    const auto calc
        = std::find_if(changes->lineChanges.begin(),
                       changes->lineChanges.end(),
                       [](const ChangeImpact::ChangedFileLines &entry) {
                           return entry.file.filename() == "calc.cpp";
                       });
    REQUIRE(calc != changes->lineChanges.end());
    CHECK_FALSE(calc->wholeFile);
    CHECK(calc->oldLines == std::vector<std::size_t>{ 2 });
    CHECK(calc->newLines == std::vector<std::size_t>{ 2 });

    const auto notes
        = std::find_if(changes->lineChanges.begin(),
                       changes->lineChanges.end(),
                       [](const ChangeImpact::ChangedFileLines &entry) {
                           return entry.file.filename() == "notes.cpp";
                       });
    REQUIRE(notes != changes->lineChanges.end());
    CHECK(notes->wholeFile);

    // Stage calc.cpp (staged-only change) and verify line hunks stay visible.
    REQUIRE(RunGit(repo, { "add", "calc.cpp" }));
    auto stagedChanges = Runner::ReadChanges(repo, "HEAD");
    REQUIRE(stagedChanges);
    const auto stagedCalc
        = std::find_if(stagedChanges->lineChanges.begin(),
                       stagedChanges->lineChanges.end(),
                       [](const ChangeImpact::ChangedFileLines &entry) {
                           return entry.file.filename() == "calc.cpp";
                       });
    REQUIRE(stagedCalc != stagedChanges->lineChanges.end());
    CHECK_FALSE(stagedCalc->wholeFile);
    CHECK(stagedCalc->oldLines == std::vector<std::size_t>{ 2 });
    CHECK(stagedCalc->newLines == std::vector<std::size_t>{ 2 });
}

TEST_CASE("Change-impact selection works end-to-end with a real per-test "
          "coverage map",
          "[canonique][runner][change-impact][coverage]")
{
    const auto fixture = Runner::ReadEnvironment("CATCH3_COVERAGE_FIXTURE");
    if (fixture.empty())
    {
        SKIP("CATCH3_COVERAGE_FIXTURE names no binary built with coverage");
    }
    const IsolatedFilesystem workspace;
    const auto binary = ResolveFixturePath(fixture);
    const auto covDir = workspace.Path("cov");

    Runner::ChildOptions collect;
    collect.arguments = { binary.string(),
                          "--coverage=" + covDir.string(),
                          "--no-history",
                          "--color=never" };
    collect.workingDirectory = workspace.Root();
    auto collected = Runner::RunAndCapture(collect);
    REQUIRE(collected);
    const std::string output = collected->output + collected->errors;
    INFO(output);
    REQUIRE(collected->status.Succeeded());
    if (output.find("not found, so there is no map") != std::string::npos)
    {
        if (!Runner::ReadEnvironment("CATCH3_COVERAGE_REQUIRE_MAP").empty())
        {
            FAIL("coverage tools are not on PATH");
        }
        SKIP("coverage tools are not on PATH");
    }

    auto loaded = ChangeImpact::LoadCoverageImpactMap(covDir);
    REQUIRE(loaded.Succeeded());
    const auto *adds = loaded.map.FindTest("Adds one");
    REQUIRE(adds != nullptr);
    std::filesystem::path fixtureSource;
    for (const auto &file : adds->files)
    {
        if (file.file.filename() == "CoverageFixture.cpp")
        {
            fixtureSource = file.file;
            break;
        }
    }
    REQUIRE_FALSE(fixtureSource.empty());
    const std::size_t addLine = FindMarkedLine(fixtureSource, "add-one");

    const auto catalog = Runner::Catalog::FromEntries(
        { MakeEntry("Adds one", fixtureSource.string(), 35),
          MakeEntry("Subtracts one", fixtureSource.string(), 41) });

    Runner::Changes changes;
    changes.root = fixtureSource.parent_path();
    changes.files = { fixtureSource };
    ChangeImpact::ChangedFileLines lineEdit;
    lineEdit.file = fixtureSource;
    lineEdit.oldLines = { addLine };
    lineEdit.newLines = { addLine };
    changes.lineChanges.push_back(std::move(lineEdit));

    Runner::PlanInputs inputs;
    inputs.catalog = &catalog;
    inputs.matched = AllIndices(catalog);
    inputs.changes = &changes;
    inputs.coverageMap = &loaded.map;

    Runner::Options selectedOptions;
    selectedOptions.selection = Runner::Selection::kChanged;
    auto selectedPlan = Runner::MakePlan(selectedOptions, inputs);
    REQUIRE(selectedPlan);
    CHECK(PlannedNames(*selectedPlan)
          == std::vector<std::string>{ "Adds one" });
    REQUIRE(selectedPlan->notes.size() == 1);
    CHECK_THAT(selectedPlan->notes.front(),
               ContainsSubstring("selected 1 of 2"));
    CHECK_THAT(selectedPlan->notes.front(), ContainsSubstring("--select=all"));

    Runner::Options fullOptions;
    fullOptions.selection = Runner::Selection::kAll;
    fullOptions.order = Runner::Order::kPriority;
    auto fullPlan = Runner::MakePlan(fullOptions, inputs);
    REQUIRE(fullPlan);
    CHECK(PlannedNames(*fullPlan)
          == std::vector<std::string>{ "Adds one", "Subtracts one" });

    // CLI rejects a missing coverage map cleanly.
    Runner::ChildOptions badCli;
    badCli.arguments
        = { binary.string(),
            "--coverage-map=" + workspace.Path("does-not-exist.json").string(),
            "--no-history",
            "--color=never" };
    badCli.workingDirectory = workspace.Root();
    auto badRun = Runner::RunAndCapture(badCli);
    REQUIRE(badRun);
    CHECK_FALSE(badRun->status.Succeeded());
}
