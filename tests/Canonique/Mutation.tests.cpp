// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Canonique/Catch3/IsolatedFilesystem.hpp>
#include <Canonique/Runner/Mutation.hpp>
#include <Progmasoft/Catch3/Matchers/String.hpp>
#include <Progmasoft/Catch3/Runner.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <Progmasoft/Runner/Files.hpp>
#include <Progmasoft/Runner/Json.hpp>
#include <Progmasoft/Runner/Options.hpp>
#include <Progmasoft/Runner/Process.hpp>
#include <Progmasoft/Runner/ProjectConfig.hpp>
#include <algorithm>
#include <csignal>
#include <filesystem>
#include <string>
#include <vector>

namespace
{
    namespace Mutation = Canonique::Catch3::Runner;
    namespace Runner = Progmasoft::Catch3::Runner;
    using Canonique::Catch3::IsolatedFilesystem;
    using Catch::Matchers::ContainsSubstring;

    bool
    HasMutant(const std::vector<Mutation::MutantCandidate> &mutants,
              Mutation::MutantKind kind,
              std::string_view original,
              std::string_view replacement)
    {
        return std::any_of(mutants.begin(),
                           mutants.end(),
                           [&](const Mutation::MutantCandidate &candidate) {
                               return candidate.kind == kind
                                      && candidate.original == original
                                      && candidate.replacement == replacement;
                           });
    }

    std::string
    FindHostCppCompiler()
    {
        const IsolatedFilesystem probeDir;
        const auto probeCpp = probeDir.WriteFile(
            "probe.cpp",
            "#include <fstream>\n"
            "#include <string>\n"
            "int main() { std::string s; return s.empty() ? 0 : 1; }\n");
#if defined(_WIN32)
        const auto probeExe = probeDir.Path("probe.exe");
#else
        const auto probeExe = probeDir.Path("probe");
#endif
        for (const char *compiler : { "clang++", "g++" })
        {
            Runner::ChildOptions probe;
            probe.arguments = { compiler,
                                "-std=c++17",
                                probeCpp.string(),
                                "-o",
                                probeExe.string() };
            probe.searchPath = true;
            auto result = Runner::RunAndCapture(probe);
            if (result && result->status.Succeeded())
            {
                return compiler;
            }
        }
        return {};
    }
} // namespace

TEST_CASE("DiscoverMutantsInSource finds comparison, logical, arithmetic, "
          "constant and removable call mutations while skipping non-code",
          "[canonique][runner][mutation]")
{
    const std::string source = "#include <vector>\n"
                               "#define IGNORED 1 + 2\n"
                               "// comment: a == b && c < d\n"
                               "/* block: x != y; Notify(1); */\n"
                               "int Compute(int a, int b) {\n"
                               "    std::vector<int> values;\n"
                               "    const auto text = \"a == b && 1 + 2\";\n"
                               "    const auto raw = R\"(x < y || false)\";\n"
                               "    int *ptr = nullptr;\n"
                               "    if (a < b && b != 0) {\n"
                               "        Notify(a);\n"
                               "        return a + 1;\n"
                               "    }\n"
                               "    bool flag = true;\n"
                               "    return flag ? b : 0;\n"
                               "}\n";

    const auto mutants
        = Mutation::DiscoverMutantsInSource("src/compute.cpp", source);

    // Expected operator categories are discovered.
    CHECK(HasMutant(mutants, Mutation::MutantKind::kComparison, "<", "<="));
    CHECK(HasMutant(mutants, Mutation::MutantKind::kComparison, "<", ">="));
    CHECK(HasMutant(mutants, Mutation::MutantKind::kComparison, "!=", "=="));
    CHECK(HasMutant(mutants, Mutation::MutantKind::kLogical, "&&", "||"));
    CHECK(HasMutant(mutants,
                    Mutation::MutantKind::kRemovedCall,
                    "Notify(a);",
                    "(void)0;"));
    CHECK(HasMutant(mutants, Mutation::MutantKind::kArithmetic, "+", "-"));
    CHECK(HasMutant(mutants, Mutation::MutantKind::kConstant, "1", "0"));
    CHECK(HasMutant(mutants, Mutation::MutantKind::kConstant, "true", "false"));
    CHECK(HasMutant(mutants, Mutation::MutantKind::kConstant, "0", "1"));

    // Comments, strings, preprocessor lines, pointer declarations and template
    // brackets must never produce mutants.
    for (const auto &mutant : mutants)
    {
        CHECK(mutant.line >= 10);
        CHECK_FALSE(mutant.original == "*");
        CHECK_FALSE(mutant.original == "==");
        CHECK_FALSE(mutant.original == "||");
        CHECK_FALSE(mutant.original == "false");
    }

    // Applying a mutant replaces only its exact span.
    const auto found = std::find_if(
        mutants.begin(),
        mutants.end(),
        [](const Mutation::MutantCandidate &candidate) {
            return candidate.kind == Mutation::MutantKind::kRemovedCall
                   && candidate.original == "Notify(a);";
        });
    REQUIRE(found != mutants.end());
    const std::string patched = Mutation::ApplyMutantToSource(source, *found);
    CHECK(patched.find("(void)0;") != std::string::npos);
    CHECK(patched.find("Notify(a);") == std::string::npos);
    CHECK(patched.find("return a + 1;") != std::string::npos);
}

TEST_CASE("DiscoverMutantsInSource skips encoding-prefixed raw strings and "
          "distinguishes multiplication from pointer declarations",
          "[canonique][runner][mutation]")
{
    const std::string source
        = "struct Foo {};\n"
          "void Take(Foo *param) {\n"
          "    const auto a = u8R\"(x == y && 1 + 2)\";\n"
          "    const auto b = LR\"(p < q || false)\";\n"
          "    const auto c = uR\"tag(\"Notify(); a != b\")tag\";\n"
          "    const auto d = UR\"(true && 0)\";\n"
          "    const auto e = u8\"m + n == 0\";\n"
          "    Foo *local = nullptr;\n"
          "    ns::Foo *qualified = nullptr;\n"
          "    (void)param; (void)a; (void)b; (void)c; (void)d; (void)e;\n"
          "    (void)local; (void)qualified;\n"
          "}\n"
          "int Multiply(int a, int b) {\n"
          "    int prod = a * b;\n"
          "    return ns::kScale * prod;\n"
          "}\n";

    const auto mutants
        = Mutation::DiscoverMutantsInSource("src/raw_and_mul.cpp", source);

    // Every mutant must come from Multiply (lines 14-15), never from raw
    // strings or pointer declarations (lines 1-12).
    REQUIRE(mutants.size() == 2);
    CHECK(mutants[0].line == 14);
    CHECK(mutants[0].kind == Mutation::MutantKind::kArithmetic);
    CHECK(mutants[0].original == "*");
    CHECK(mutants[0].replacement == "/");
    CHECK(mutants[1].line == 15);
    CHECK(mutants[1].kind == Mutation::MutantKind::kArithmetic);
    CHECK(mutants[1].original == "*");
    CHECK(mutants[1].replacement == "/");
}

TEST_CASE("DiscoverMutantsInSource attaches covering tests and respects "
          "changed-line filters",
          "[canonique][runner][mutation]")
{
    const std::string source = "int Add(int a, int b) {\n"
                               "    return a + b;\n"
                               "}\n"
                               "int Sub(int a, int b) {\n"
                               "    return a - b;\n"
                               "}\n";

    Mutation::CoverageImpactMap coverage;
    coverage.AddTest({ "Tests Add", { { "/repo/src/math.cpp", { 2 } } } });
    coverage.AddTest({ "Tests Sub", { { "/repo/src/math.cpp", { 5 } } } });

    const auto allMutants
        = Mutation::DiscoverMutantsInSource("/repo/src/math.cpp",
                                            source,
                                            &coverage);
    REQUIRE(allMutants.size() == 2);
    CHECK(allMutants[0].line == 2);
    CHECK(allMutants[0].coveringTests
          == std::vector<std::string>{ "Tests Add" });
    CHECK(allMutants[1].line == 5);
    CHECK(allMutants[1].coveringTests
          == std::vector<std::string>{ "Tests Sub" });

    Mutation::ChangedFileLines edit;
    edit.file = "/repo/src/math.cpp";
    edit.newLines = { 5 };
    const std::vector<Mutation::ChangedFileLines> changed{ edit };

    const auto changedOnly
        = Mutation::DiscoverMutantsInSource("/repo/src/math.cpp",
                                            source,
                                            &coverage,
                                            &changed);
    REQUIRE(changedOnly.size() == 1);
    CHECK(changedOnly.front().line == 5);
    CHECK(changedOnly.front().original == "-");
}

TEST_CASE("RunMutationTesting restores files, runs only covering tests, "
          "handles outcomes and formats reports",
          "[canonique][runner][mutation]")
{
    const IsolatedFilesystem workspace;
    const std::string originalSource = "int Check(int x) {\n"
                                       "    if (x < 10) {\n"
                                       "        return x + 1;\n"
                                       "    }\n"
                                       "    return x - 1;\n"
                                       "}\n";
    const auto sourceFile
        = workspace.WriteFile("src/check.cpp", originalSource);

    Mutation::CoverageImpactMap coverage;
    // Line 2 (`<` and `10`) and line 3 (`+` and `1`) are covered; line 5 is
    // intentionally uncovered.
    coverage.AddTest({ "Tests branch", { { sourceFile, { 2 } } } });
    coverage.AddTest({ "Tests add", { { sourceFile, { 3 } } } });

    SECTION("dry run lists covered candidates without touching disk")
    {
        Mutation::MutationOptions options;
        options.targets = { sourceFile };
        options.coverageMap = &coverage;
        options.dryRun = true;
        bool callbackInvoked = false;
        options.callbacks.build = [&](std::string &) {
            callbackInvoked = true;
            return true;
        };

        const auto report = Mutation::RunMutationTesting(options);
        REQUIRE(report.Succeeded());
        CHECK(report.dryRun);
        CHECK_FALSE(callbackInvoked);
        CHECK(report.noCoveringTests > 0);
        const std::string summary = Mutation::FormatMutationSummary(report);
        CHECK_THAT(summary, ContainsSubstring("Mutation dry run:"));
        CHECK_THAT(summary, ContainsSubstring("uncovered skipped"));

        auto onDisk = Runner::ReadFile(sourceFile);
        REQUIRE(onDisk);
        CHECK(*onDisk == originalSource);
    }

    SECTION("full run kills, detects survivors/timeouts/build-errors and "
            "always restores original source")
    {
        Mutation::MutationOptions options;
        options.targets = { sourceFile };
        options.coverageMap = &coverage;

        std::vector<std::string> observedBuildContents;
        std::vector<std::vector<std::string>> observedCoveringTests;

        options.callbacks.build = [&](std::string &errorOut) {
            auto text = Runner::ReadFile(sourceFile);
            REQUIRE(text);
            observedBuildContents.push_back(*text);
            // Simulate a compile error on one specific mutation (`<=`).
            if (text->find("x <= 10") != std::string::npos)
            {
                errorOut = "simulated build failure";
                return false;
            }
            return true;
        };
        options.callbacks.runTests =
            [&](const Mutation::MutantCandidate &mutant, std::string &detail) {
                if (mutant.id == "baseline")
                {
                    return Mutation::MutantStatus::kSurvived;
                }
                observedCoveringTests.push_back(mutant.coveringTests);
                if (mutant.original == "<" && mutant.replacement == ">=")
                {
                    detail = "loop timeout";
                    return Mutation::MutantStatus::kTimedOut;
                }
                if (mutant.original == "10" && mutant.replacement == "0")
                {
                    detail = "1 covering test passed";
                    return Mutation::MutantStatus::kSurvived;
                }
                detail = "assertion failed";
                return Mutation::MutantStatus::kKilled;
            };

        const auto report = Mutation::RunMutationTesting(options);
        REQUIRE(report.Succeeded());
        CHECK_FALSE(report.dryRun);
        CHECK(report.buildErrors == 1);
        CHECK(report.timedOut == 1);
        CHECK(report.survived == 1);
        CHECK(report.killed == 2);
        CHECK(report.noCoveringTests == 2); // `-` and `1` on uncovered line 5
        CHECK(report.Viable() == 4);
        CHECK(report.Detected() == 3);
        CHECK(report.MutationScore() == 75.0);

        // Every executed mutant received only the covering test(s) for its
        // mutated line.
        for (const auto &tests : observedCoveringTests)
        {
            REQUIRE(tests.size() == 1);
            CHECK((tests.front() == "Tests branch"
                   || tests.front() == "Tests add"));
        }

        // At least one build saw mutated source on disk, and the file is
        // restored byte-for-byte afterward.
        CHECK(std::any_of(observedBuildContents.begin(),
                          observedBuildContents.end(),
                          [&](const std::string &content) {
                              return content != originalSource;
                          }));
        auto restored = Runner::ReadFile(sourceFile);
        REQUIRE(restored);
        CHECK(*restored == originalSource);

        const std::string summary = Mutation::FormatMutationSummary(report);
        CHECK_THAT(summary, ContainsSubstring("SURVIVED ["));
        CHECK_THAT(summary, ContainsSubstring("check.cpp:2:"));
        CHECK_THAT(summary, ContainsSubstring("'10' -> '0'"));
        CHECK_THAT(summary, ContainsSubstring("score: 75.0%"));

        auto parsedJson
            = Runner::ParseJson(Mutation::FormatMutationJson(report));
        REQUIRE(parsedJson);
        CHECK((*parsedJson)["format"].AsString() == "catch3-mutation");
        CHECK((*parsedJson)["version"].AsInteger() == 1);
        CHECK((*parsedJson)["summary"]["killed"].AsInteger() == 2);
        CHECK((*parsedJson)["summary"]["survived"].AsInteger() == 1);
        CHECK((*parsedJson)["summary"]["timedOut"].AsInteger() == 1);
        CHECK((*parsedJson)["summary"]["buildErrors"].AsInteger() == 1);
    }

    SECTION("limit caps the number of evaluated mutants")
    {
        Mutation::MutationOptions options;
        options.targets = { sourceFile };
        options.coverageMap = &coverage;
        options.limit = 2;
        options.callbacks.build = [](std::string &) {
            return true;
        };
        options.callbacks.runTests = [](const Mutation::MutantCandidate &mutant,
                                        std::string &) {
            return mutant.id == "baseline" ? Mutation::MutantStatus::kSurvived
                                           : Mutation::MutantStatus::kKilled;
        };

        const auto report = Mutation::RunMutationTesting(options);
        REQUIRE(report.Succeeded());
        CHECK(report.killed == 2);
    }

    SECTION("baseline build failure aborts cleanly without mutating files")
    {
        Mutation::MutationOptions options;
        options.targets = { sourceFile };
        options.callbacks.build = [](std::string &errorOut) {
            errorOut = "broken tree";
            return false;
        };
        options.callbacks.runTests
            = [](const Mutation::MutantCandidate &, std::string &) {
                  return Mutation::MutantStatus::kSurvived;
              };
        const auto report = Mutation::RunMutationTesting(options);
        CHECK_FALSE(report.Succeeded());
        REQUIRE(report.errors.size() == 1);
        CHECK_THAT(report.errors.front(),
                   ContainsSubstring("baseline build failed"));
    }

    SECTION("baseline test failure aborts cleanly without mutating files")
    {
        Mutation::MutationOptions options;
        options.targets = { sourceFile };
        options.coverageMap = &coverage;
        int builds = 0;
        options.callbacks.build = [&](std::string &) {
            ++builds;
            return true;
        };
        options.callbacks.runTests
            = [](const Mutation::MutantCandidate &, std::string &detail) {
                  detail = "pre-existing failure";
                  return Mutation::MutantStatus::kKilled;
              };

        const auto report = Mutation::RunMutationTesting(options);
        CHECK_FALSE(report.Succeeded());
        CHECK(builds == 1);
        CHECK(report.killed == 0);
        REQUIRE(report.errors.size() == 1);
        CHECK_THAT(report.errors.front(),
                   ContainsSubstring("baseline tests failed"));
    }

    SECTION("concurrent external source edits abort without overwriting")
    {
        // Case 1: file modified externally before the first mutation starts.
        const std::string externalEdit = "// edited externally\n";
        Mutation::MutationOptions beforeOptions;
        beforeOptions.targets = { sourceFile };
        beforeOptions.coverageMap = &coverage;
        beforeOptions.callbacks.build = [&](std::string &) {
            (void)Runner::WriteFileAtomically(sourceFile, externalEdit);
            return true;
        };
        beforeOptions.callbacks.runTests
            = [](const Mutation::MutantCandidate &, std::string &) {
                  return Mutation::MutantStatus::kSurvived;
              };
        const auto beforeReport = Mutation::RunMutationTesting(beforeOptions);
        CHECK_FALSE(beforeReport.Succeeded());
        CHECK_THAT(beforeReport.errors.front(),
                   ContainsSubstring("changed on disk before mutation"));
        auto onDisk = Runner::ReadFile(sourceFile);
        REQUIRE(onDisk);
        CHECK(*onDisk == externalEdit);

        // Reset and test Case 2: file modified externally while a mutation is
        // active on disk.
        REQUIRE(Runner::WriteFileAtomically(sourceFile, originalSource));
        Mutation::MutationOptions duringOptions;
        duringOptions.targets = { sourceFile };
        duringOptions.coverageMap = &coverage;
        int buildCalls = 0;
        duringOptions.callbacks.build = [&](std::string &) {
            ++buildCalls;
            if (buildCalls == 2)
            {
                (void)Runner::WriteFileAtomically(sourceFile, externalEdit);
            }
            return true;
        };
        duringOptions.callbacks.runTests
            = [](const Mutation::MutantCandidate &mutant, std::string &) {
                  return mutant.id == "baseline"
                             ? Mutation::MutantStatus::kSurvived
                             : Mutation::MutantStatus::kKilled;
              };
        const auto duringReport = Mutation::RunMutationTesting(duringOptions);
        CHECK_FALSE(duringReport.Succeeded());
        CHECK_THAT(duringReport.errors.front(),
                   ContainsSubstring("modified externally during mutation"));
        onDisk = Runner::ReadFile(sourceFile);
        REQUIRE(onDisk);
        CHECK(*onDisk == externalEdit);
    }

    SECTION("interrupted run restores active mutation and performs clean "
            "rebuild")
    {
        Mutation::MutationOptions options;
        options.targets = { sourceFile };
        options.coverageMap = &coverage;
        int buildCalls = 0;
        bool sawCleanFinalBuild = false;
        options.callbacks.build = [&](std::string &) {
            ++buildCalls;
            if (buildCalls == 2)
            {
                // Raise SIGINT while the first mutation is active on disk.
                std::raise(SIGINT);
            }
            else if (buildCalls == 3)
            {
                auto text = Runner::ReadFile(sourceFile);
                sawCleanFinalBuild = text && *text == originalSource;
            }
            return true;
        };
        options.callbacks.runTests = [](const Mutation::MutantCandidate &mutant,
                                        std::string &) {
            return mutant.id == "baseline" ? Mutation::MutantStatus::kSurvived
                                           : Mutation::MutantStatus::kKilled;
        };

        const auto report = Mutation::RunMutationTesting(options);
        CHECK_FALSE(report.Succeeded());
        REQUIRE_FALSE(report.errors.empty());
        CHECK_THAT(report.errors.front(), ContainsSubstring("interrupted"));
        CHECK(buildCalls == 3);
        CHECK(sawCleanFinalBuild);
        auto restored = Runner::ReadFile(sourceFile);
        REQUIRE(restored);
        CHECK(*restored == originalSource);
    }

    SECTION("final clean rebuild failure is propagated into report errors")
    {
        Mutation::MutationOptions options;
        options.targets = { sourceFile };
        options.coverageMap = &coverage;
        options.limit = 1;
        int buildCalls = 0;
        options.callbacks.build = [&](std::string &errorOut) {
            ++buildCalls;
            if (buildCalls == 3)
            {
                errorOut = "clean rebuild broken";
                return false;
            }
            return true;
        };
        options.callbacks.runTests = [](const Mutation::MutantCandidate &mutant,
                                        std::string &) {
            return mutant.id == "baseline" ? Mutation::MutantStatus::kSurvived
                                           : Mutation::MutantStatus::kKilled;
        };

        const auto report = Mutation::RunMutationTesting(options);
        CHECK_FALSE(report.Succeeded());
        REQUIRE(report.errors.size() == 1);
        CHECK_THAT(report.errors.front(),
                   ContainsSubstring("final clean rebuild failed"));
    }
}

TEST_CASE("--mutate options parse on CLI and catch3.json and run dry-run "
          "through RunTests",
          "[canonique][runner][mutation]")
{
    auto parsed = Runner::ParseOptions({ "--mutate=src/a.cpp",
                                         "--mutate=src/b.cpp",
                                         "--mutate-build=cmake --build build",
                                         "--mutate-limit=25",
                                         "--mutate-timeout=4.5",
                                         "--mutate-json=out/mut.json" });
    REQUIRE(parsed);
    CHECK(parsed->mode == Runner::Mode::kMutate);
    CHECK(parsed->mutateTargets
          == std::vector<std::string>{ "src/a.cpp", "src/b.cpp" });
    CHECK(parsed->mutateBuildCommand == "cmake --build build");
    CHECK(parsed->mutateLimit == 25U);
    CHECK(parsed->mutateTimeout == std::chrono::milliseconds{ 4500 });
    CHECK(parsed->mutateJsonPath == "out/mut.json");

    CHECK_FALSE(Runner::ParseOptions({ "--mutate=src/a.cpp" }));
    CHECK_FALSE(Runner::ParseOptions({ "--mutate-dry-run" }));
    CHECK(Runner::ParseOptions({ "--mutate=src/a.cpp", "--mutate-dry-run" }));
    CHECK_THAT(Runner::HelpText("tests"), ContainsSubstring("--mutate=PATH"));

    const IsolatedFilesystem workspace;
    const auto cfgDir = workspace.CreateDirectory("proj");
    const auto cfgFile = workspace.WriteFile(
        "proj/catch3.json",
        R"({"version": 1, "mutate-build": "ninja -C build", "mutate-limit": 10, "mutate-timeout": 5, "mutate-json": "reports/mut.json"})");
    auto combined
        = Runner::ParseCommandLine({ "--config=" + cfgFile.string() }, cfgDir);
    REQUIRE(combined);
    CHECK(combined->mutateBuildCommand == "ninja -C build");
    CHECK(combined->mutateLimit == 10U);
    CHECK(combined->mutateTimeout == std::chrono::milliseconds{ 5000 });
    CHECK(std::filesystem::path{ combined->mutateJsonPath }
          == (cfgDir / "reports/mut.json").lexically_normal());

    // End-to-end RunTests invocation in dry-run mode writing JSON report.
    const auto srcFile
        = workspace.WriteFile("proj/calc.cpp",
                              "int Double(int x) { return x + x; }\n");
    const auto covFile = workspace.WriteFile(
        "proj/coverage.json",
        std::string{
            R"({"version": 1, "tests": [{"name": "Doubles", "files": [{"file": ")" }
            + srcFile.generic_string() + R"(", "lines": [1]}]}]})");
    const auto outJson = workspace.Path("proj/mutation.json");

    const int exitCode
        = Progmasoft::Catch3::RunTests({ "tests",
                                         "--no-config",
                                         "--mutate=" + srcFile.string(),
                                         "--mutate-dry-run",
                                         "--coverage-map=" + covFile.string(),
                                         "--mutate-json=" + outJson.string() });
    CHECK(exitCode == 0);

    auto jsonText = Runner::ReadFile(outJson);
    REQUIRE(jsonText);
    auto json = Runner::ParseJson(*jsonText);
    REQUIRE(json);
    CHECK((*json)["format"].AsString() == "catch3-mutation");
    CHECK((*json)["dryRun"].AsBoolean());
    REQUIRE((*json)["mutants"].Items().size() == 1);
    CHECK((*json)["mutants"].Items().front()["original"].AsString() == "+");
    CHECK((*json)["mutants"].Items().front()["coveringTests"].Items().size()
          == 1);
}

TEST_CASE("End-to-end mutation run rebuilds a real C++ program, kills a "
          "tested mutant and reports a surviving mutant",
          "[canonique][runner][mutation]")
{
    const std::string compiler = FindHostCppCompiler();
    if (compiler.empty())
    {
        SKIP("no C++ compiler (clang++ or g++) available on PATH");
    }

    const IsolatedFilesystem workspace;
    const std::string originalSource
        = "#include <fstream>\n"
          "#include <string>\n"
          "int Add(int a, int b) {\n"
          "    return a + b;\n"
          "}\n"
          "bool IsNonNegative(int v) {\n"
          "    return v >= 0;\n"
          "}\n"
          "int main(int argc, char **argv) {\n"
          "    bool runAdd = true;\n"
          "    bool runSign = true;\n"
          "    for (int i = 1; i < argc; ++i) {\n"
          "        std::string arg = argv[i];\n"
          "        if (arg.rfind(\"--input-file=\", 0) == 0) {\n"
          "            std::ifstream in(arg.substr(13));\n"
          "            std::string "
          "content((std::istreambuf_iterator<char>(in)),\n"
          "                                std::istreambuf_iterator<char>());\n"
          "            runAdd = content.find(\"Tests Add\") != "
          "std::string::npos;\n"
          "            runSign = content.find(\"Tests Sign\") != "
          "std::string::npos;\n"
          "        }\n"
          "    }\n"
          "    if (runAdd && Add(2, 3) != 5) { return 42; }\n"
          "    if (runSign && !IsNonNegative(5)) { return 42; }\n"
          "    return 0;\n"
          "}\n";
    const auto cppFile = workspace.WriteFile("mini.cpp", originalSource);
#if defined(_WIN32)
    const auto exeFile = workspace.Path("mini.exe");
#else
    const auto exeFile = workspace.Path("mini");
#endif

    Mutation::CoverageImpactMap coverage;
    // Line 4 (`return a + b;`) is strictly tested; line 7 (`return v >= 0;`)
    // only tests v == 5, so `>=` -> `>` survives while `>=` -> `<` is killed!
    coverage.AddTest({ "Tests Add", { { cppFile, { 4 } } } });
    coverage.AddTest({ "Tests Sign", { { cppFile, { 7 } } } });

    Mutation::MutationOptions options;
    options.targets = { cppFile };
    options.workingDirectory = workspace.Root();
    options.buildCommand = compiler + " -std=c++17 \"" + cppFile.string()
                           + "\" -o \"" + exeFile.string() + "\"";
    options.testBinary = exeFile;
    options.coverageMap = &coverage;
    options.timeout = std::chrono::milliseconds{ 10000 };

    const auto report = Mutation::RunMutationTesting(options);
    INFO(Mutation::FormatMutationSummary(report));
    REQUIRE(report.Succeeded());
    CHECK(report.buildErrors == 0);
    // Line 4: `+` -> `-` (killed).
    // Line 7: `>=` -> `>` (survived!), `>=` -> `<` (killed), `0` -> `1`
    // (survived because test only checks v == 5!).
    CHECK(report.killed == 2);
    CHECK(report.survived == 2);

    // Original source file must be restored byte-for-byte on disk.
    auto restored = Runner::ReadFile(cppFile);
    REQUIRE(restored);
    CHECK(*restored == originalSource);

    // Non-42 exit code from the test binary (e.g. runner/infrastructure error
    // code 1) must be propagated as an error rather than counted as a kill.
    const std::string infraErrorSource
        = "#include <fstream>\n"
          "int Add(int a, int b) { return a + b; }\n"
          "int main() { return Add(2, 3) == 5 ? 0 : 1; }\n";
    const auto infraCpp = workspace.WriteFile("infra.cpp", infraErrorSource);
#if defined(_WIN32)
    const auto infraExe = workspace.Path("infra.exe");
#else
    const auto infraExe = workspace.Path("infra");
#endif
    Mutation::CoverageImpactMap infraCov;
    infraCov.AddTest({ "Infra", { { infraCpp, { 2 } } } });
    Mutation::MutationOptions infraOptions;
    infraOptions.targets = { infraCpp };
    infraOptions.workingDirectory = workspace.Root();
    infraOptions.buildCommand = compiler + " -std=c++17 \"" + infraCpp.string()
                                + "\" -o \"" + infraExe.string() + "\"";
    infraOptions.testBinary = infraExe;
    infraOptions.coverageMap = &infraCov;
    infraOptions.timeout = std::chrono::milliseconds{ 10000 };

    const auto infraReport = Mutation::RunMutationTesting(infraOptions);
    CHECK_FALSE(infraReport.Succeeded());
    CHECK(infraReport.killed == 0);
    REQUIRE_FALSE(infraReport.errors.empty());
    CHECK_THAT(infraReport.errors.front(),
               ContainsSubstring("infrastructure error"));
}
