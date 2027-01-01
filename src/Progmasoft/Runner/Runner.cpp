// Copyright (c) 2026 Progmasoft.
// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Progmasoft/Catch3/Config.hpp>
#include <Progmasoft/Catch3/Interfaces/IRegistryHub.hpp>
#include <Progmasoft/Catch3/Interfaces/ITestCaseRegistry.hpp>
#include <Progmasoft/Catch3/Internal/CompilerCapabilities.hpp>
#include <Progmasoft/Catch3/Internal/Context.hpp>
#include <Progmasoft/Catch3/Internal/StartupExceptionRegistry.hpp>
#include <Progmasoft/Catch3/Internal/TestCaseRegistryImpl.hpp>
#include <Progmasoft/Catch3/Runner.hpp>
#include <Progmasoft/Catch3/Session.hpp>
#include <Progmasoft/Catch3/UserConfig.hpp>
#include <Progmasoft/Catch3/Version.hpp>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <random>
#include <system_error>

#include "Analysis.hpp"
#include "Catalog.hpp"
#include "Console.hpp"
#include "CoverageReport.hpp"
#include "Execution.hpp"
#include "Files.hpp"
#include "Git.hpp"
#include "Hash.hpp"
#include "History.hpp"
#include "Json.hpp"
#include "Options.hpp"
#include "Planner.hpp"
#include "Process.hpp"
#include "ProjectConfig.hpp"
#include "ResultImport.hpp"
#include "RunnerParts.hpp"
#include "Scheduler.hpp"

namespace Progmasoft::Catch3
{
    namespace
    {
        using Runner::Cli::Analytics;
        using Runner::Cli::Approve;
        using Runner::Cli::ExitCodeOf;
        using Runner::Cli::HistoryDirectory;
        using Runner::Cli::HistoryFileOf;
        using Runner::Cli::Import;
        using Runner::Cli::List;
        using Runner::Cli::LoadCoverageMapIfRequested;
        using Runner::Cli::Mutate;
        using Runner::Cli::PrintError;
        using Runner::Cli::ReadChangesOnce;
        using Runner::Cli::ResolveListSelection;
        using Runner::Cli::SaveHistory;
        using Runner::Cli::SourceDirectory;
        using Runner::Cli::UnixMilliseconds;
        using Runner::Cli::WriteReports;

        /// Problems found while the tests registered, such as two tests of
        /// the same name; reported before anything runs.
        bool
        ReportStartupErrors()
        {
#if !defined(CATCH_CONFIG_DISABLE_EXCEPTIONS)
            const auto &exceptions = Catch::getRegistryHub()
                                         .getStartupExceptionRegistry()
                                         .getExceptions();
            if (exceptions.empty())
            {
                return false;
            }
            std::fprintf(stderr, "error: the tests could not be registered:\n");
            for (const auto &exception : exceptions)
            {
                try
                {
                    std::rethrow_exception(exception);
                }
                catch (const std::exception &error)
                {
                    std::fprintf(stderr, "  %s\n", error.what());
                }
                catch (...)
                {
                    std::fprintf(stderr, "  an unknown exception\n");
                }
            }
            return true;
#else
            return false;
#endif
        }

        bool
        BazelTest()
        {
#if defined(CATCH_CONFIG_BAZEL_SUPPORT)
            return true;
#else
            return Runner::HasEnvironment("BAZEL_TEST");
#endif
        }

        /// Bazel passes what it wants through the environment; it wins over
        /// the command line, as `bazel test --test_filter` expects.
        void
        ApplyBazel(Runner::Options &options, std::vector<std::string> &notes)
        {
            const std::string xml = Runner::ReadEnvironment("XML_OUTPUT_FILE");
            if (!xml.empty() && options.junitPath.empty())
            {
                options.junitPath = xml;
            }
            const std::string filter
                = Runner::ReadEnvironment("TESTBRIDGE_TEST_ONLY");
            if (!filter.empty())
            {
                options.testSpecs = { filter };
            }
            const std::string index
                = Runner::ReadEnvironment("TEST_SHARD_INDEX");
            const std::string total
                = Runner::ReadEnvironment("TEST_TOTAL_SHARDS");
            const std::string status
                = Runner::ReadEnvironment("TEST_SHARD_STATUS_FILE");
            if (!index.empty() && !total.empty())
            {
                auto parsed = Runner::ParseOptions(
                    { "--shard=" + index + "/" + total });
                if (parsed)
                {
                    options.shard = parsed->shard;
                    if (!status.empty())
                    {
                        // Bazel needs to see that the shard was read.
                        static_cast<void>(
                            Runner::WriteFileAtomically(status, ""));
                    }
                }
                else
                {
                    notes.push_back("ignoring Bazel's shard " + index + "/"
                                    + total + ": "
                                    + parsed.GetError().Message());
                }
            }
            const std::string seed
                = Runner::ReadEnvironment("TEST_RANDOM_SEED");
            if (!seed.empty())
            {
                auto parsed = Runner::ParseOptions({ "--seed=" + seed });
                if (parsed)
                {
                    options.seed = parsed->seed;
                    options.seedGiven = true;
                }
            }
            const std::string outputs
                = Runner::ReadEnvironment("TEST_UNDECLARED_OUTPUTS_DIR");
            if (!outputs.empty() && options.jsonPath.empty())
            {
                options.jsonPath
                    = (std::filesystem::path{ outputs } / "catch3.json")
                          .string();
            }
            if (options.historyDirectory.empty()
                && !Runner::HasEnvironment("CATCH3_HISTORY"))
            {
                // A sandboxed test has nowhere lasting to keep history.
                options.historyEnabled = false;
            }
        }

        int
        Run(const std::vector<std::string> &arguments)
        {
            const std::filesystem::path program = Runner::CurrentExecutable(
                arguments.empty() ? nullptr : arguments.front().c_str());
            const std::string programName
                = program.empty() ? "tests" : program.stem().string();
            std::vector<std::string> rest;
            if (arguments.size() > 1)
            {
                rest.assign(arguments.begin() + 1, arguments.end());
            }
            std::error_code here;
            auto parsed
                = Runner::ParseCommandLine(rest,
                                           std::filesystem::current_path(here));
            if (!parsed)
            {
                PrintError(parsed.GetError().Message());
                return Catch::UnspecifiedErrorExitCode;
            }
            Runner::Options options = std::move(*parsed);
            options.programName = programName;

            if (options.mode == Runner::Mode::kHelp)
            {
                PrintHelp(programName);
                return 0;
            }
            if (options.mode == Runner::Mode::kVersion)
            {
                std::printf("Catch3 %s\n", kVersion);
                return 0;
            }
            // Importing does not touch the tests of this binary.
            if (options.mode == Runner::Mode::kImport)
            {
                return Import(options, program, programName);
            }
            // Promoting pending approval files does not run tests.
            if (options.mode == Runner::Mode::kApprove)
            {
                return Approve(options);
            }
            // Mutation testing mutates target sources, rebuilds, and runs
            // covering tests via subprocesses.
            if (options.mode == Runner::Mode::kMutate)
            {
                return Mutate(options, program);
            }
            // Always false only without exceptions, where nothing is recorded.
            // cppcheck-suppress knownConditionTrueFalse
            if (ReportStartupErrors())
            {
                return Catch::UnspecifiedErrorExitCode;
            }
            if (options.filenamesAsTags)
            {
                Catch::getMutableRegistryHub()
                    .getMutableTestCaseRegistry()
                    .enableFilenameTags();
            }
            if (options.mode == Runner::Mode::kWorker)
            {
                return Runner::RunWorker(options, programName);
            }

            std::vector<std::string> notes;
            if (!options.configPath.empty()
                && options.verbosity == Runner::Verbosity::kVerbose)
            {
                notes.push_back("configuration from " + options.configPath);
            }
            if (BazelTest())
            {
                ApplyBazel(options, notes);
            }
            if (options.mode == Runner::Mode::kListTests
                && options.listFormat == Runner::ListFormat::kNames
                && options.testSpecs.empty()
                && options.selection == Runner::Selection::kAll
                && options.shard.count <= 1 && options.coverageMap.empty()
                && !options.historyEnabled)
            {
                if (auto status = Runner::Catalog::ValidateRegistry(); !status)
                {
                    PrintError(status.GetError().Message());
                    return Catch::UnspecifiedErrorExitCode;
                }
                const auto &handles = Catch::getRegistryHub()
                                          .getTestCaseRegistry()
                                          .getAllTests();
                std::string out;
                out.reserve(handles.size() * 32);
                for (const auto &handle : handles)
                {
                    const auto &info = handle.getTestCaseInfo();
                    if (info.isHidden() || (options.noThrow && info.throws()))
                    {
                        continue;
                    }
                    out.append(info.name);
                    out.push_back('\n');
                }
                if (!out.empty())
                {
                    std::fwrite(out.data(), 1, out.size(), stdout);
                }
                return 0;
            }
            if (!options.seedGiven && options.mode != Runner::Mode::kListTests
                && options.mode != Runner::Mode::kListTags)
            {
                std::random_device device;
                options.seed = device();
            }

            const auto isPlainExactSpec = [](std::string_view spec) noexcept {
                if (spec.empty() || spec.front() == ' ' || spec.front() == '\t'
                    || spec.back() == ' ' || spec.back() == '\t')
                {
                    return false;
                }
                return spec.find_first_of(R"(*,[]~\"#)")
                       == std::string_view::npos;
            };
            std::optional<Runner::Catalog> loadedCatalog;
            std::vector<std::size_t> matched;
            std::vector<std::string> unmatched;
            std::optional<Canonique::Catch3::Runner::CoverageImpactMap>
                coverageMap;
            if (!LoadCoverageMapIfRequested(options, coverageMap))
            {
                return Catch::UnspecifiedErrorExitCode;
            }
            if (options.mode == Runner::Mode::kRun && options.inProcess
                && options.testSpecs.size() == 1
                && isPlainExactSpec(options.testSpecs.front())
                && options.sections.empty() && options.paths.empty()
                && !options.historyEnabled && !options.incremental
                && options.selection == Runner::Selection::kAll
                && options.shard.count <= 1 && options.coverageMap.empty()
                && options.coverageDirectory.empty() && !options.replayFailures)
            {
                auto exact
                    = Runner::Catalog::LoadExact(options.testSpecs.front(),
                                                 !options.noThrow);
                if (!exact)
                {
                    PrintError(exact.GetError().Message());
                    return Catch::UnspecifiedErrorExitCode;
                }
                if (exact->has_value())
                {
                    loadedCatalog = std::move(**exact);
                    matched.reserve(loadedCatalog->Tests().size());
                    for (std::size_t i = 0; i < loadedCatalog->Tests().size();
                         ++i)
                    {
                        matched.push_back(i);
                    }
                    if (matched.empty())
                    {
                        unmatched.push_back(options.testSpecs.front());
                    }
                }
            }
            if (!loadedCatalog)
            {
                auto fullCatalog = Runner::Catalog::Load();
                if (!fullCatalog)
                {
                    PrintError(fullCatalog.GetError().Message());
                    return Catch::UnspecifiedErrorExitCode;
                }
                loadedCatalog = std::move(*fullCatalog);
                if (options.testSpecs.empty() && options.sections.empty()
                    && options.paths.empty())
                {
                    matched.reserve(loadedCatalog->Tests().size());
                    for (const auto &entry : loadedCatalog->Tests())
                    {
                        if (!entry.hidden
                            && (!options.noThrow
                                || !loadedCatalog->Handles()[entry.index]
                                        .getTestCaseInfo()
                                        .throws()))
                        {
                            matched.push_back(entry.index);
                        }
                    }
                }
                else
                {
                    const Catch::Config config{
                        Runner::ToConfigData(options, programName)
                    };
                    const auto &invalid = config.testSpec().getInvalidSpecs();
                    if (!invalid.empty())
                    {
                        for (const auto &spec : invalid)
                        {
                            PrintError("invalid test spec: " + spec);
                        }
                        return Catch::InvalidTestSpecExitCode;
                    }
                    matched = loadedCatalog->Match(config, unmatched);
                }
            }
            const Runner::Catalog &catalog = *loadedCatalog;
            catalog.KeepBenchmarks(options, matched);
            const std::filesystem::path historyFile
                = HistoryFileOf(options, program, programName);
            std::optional<Runner::Changes> changes;
            if (options.mode == Runner::Mode::kListTests
                || options.mode == Runner::Mode::kListTags)
            {
                if (!ResolveListSelection(options,
                                          catalog,
                                          historyFile,
                                          coverageMap ? &*coverageMap : nullptr,
                                          changes,
                                          matched,
                                          notes))
                {
                    return Catch::UnspecifiedErrorExitCode;
                }
                return List(options, catalog, matched, programName);
            }

            Runner::History history;
            if (options.historyEnabled
                || options.mode == Runner::Mode::kAnalytics)
            {
                auto loaded = Runner::History::Load(historyFile);
                if (loaded)
                {
                    history = std::move(*loaded);
                }
                else
                {
                    notes.push_back("the history could not be read: "
                                    + loaded.GetError().Message());
                }
            }
            if (options.mode == Runner::Mode::kAnalytics)
            {
                return Analytics(options, history, historyFile);
            }

            std::string binaryFingerprint;
            if (options.historyEnabled || options.incremental)
            {
                auto digest = Runner::Sha256File(program);
                binaryFingerprint = digest ? *digest : std::string{};
            }

            if (options.selection == Runner::Selection::kChanged
                || options.selection == Runner::Selection::kSmart
                || coverageMap.has_value())
            {
                ReadChangesOnce(options, catalog, changes, notes);
            }

            Runner::PlanInputs inputs;
            inputs.catalog = &catalog;
            inputs.matched = matched;
            inputs.unmatchedSpecs = unmatched;
            inputs.history = options.historyEnabled ? &history : nullptr;
            inputs.changes = changes ? &*changes : nullptr;
            inputs.coverageMap = coverageMap ? &*coverageMap : nullptr;
            inputs.binaryFingerprint = binaryFingerprint;
            if (options.historyEnabled || options.incremental)
            {
                // The variables handed to the tests on purpose are inputs
                // whether or not they were declared.
                std::vector<std::string> variables
                    = options.incrementalEnvironment;
                variables.insert(variables.end(),
                                 options.passedEnvironment.begin(),
                                 options.passedEnvironment.end());
                inputs.inputsFingerprint
                    = Runner::DeclaredInputsDigest(options.incrementalInputs,
                                                   std::move(variables));
            }
            auto plan = Runner::MakePlan(options, inputs);
            if (!plan)
            {
                PrintError(plan.GetError().Message());
                return Catch::UnspecifiedErrorExitCode;
            }
            notes.insert(notes.end(), plan->notes.begin(), plan->notes.end());

            // Before anything runs: a baseline that cannot be read stops here.
            auto gate = Canonique::Catch3::Runner::PrepareBenchGate(
                options,
                HistoryDirectory(options, program),
                programName);
            if (!gate)
            {
                PrintError(gate.GetError().Message());
                return Catch::UnspecifiedErrorExitCode;
            }

            Runner::ConsoleReport console{ options, stdout };
            const std::size_t workers
                = options.inProcess
                      ? 1
                      : std::max<std::size_t>(
                            1,
                            std::min<std::size_t>(
                                options.jobs == 0 ? Runner::HardwareThreads()
                                                  : options.jobs,
                                plan->tests.size()));
            console.RunStarting(plan->tests.size(),
                                workers,
                                options.seed,
                                notes);

            std::string guard = options.exitGuardPath;
            if (BazelTest() && guard.empty())
            {
                guard = Runner::ReadEnvironment("TEST_PREMATURE_EXIT_FILE");
            }
            if (!guard.empty())
            {
                if (auto status = Runner::CreatePrivateFile(guard); !status)
                {
                    PrintError("the exit guard file: "
                               + status.GetError().Message());
                    return Catch::UnspecifiedErrorExitCode;
                }
            }

            if (!options.coverageDirectory.empty())
            {
                if (auto status = Runner::PrepareCoverageDirectory(
                        options.coverageDirectory);
                    !status)
                {
                    PrintError(status.GetError().Message());
                    return Catch::UnspecifiedErrorExitCode;
                }
            }

            const auto started = std::chrono::steady_clock::now();
            RunResult run;
            run.binary = programName;
            run.seed = options.seed;
            run.shardIndex = options.shard.index;
            run.shardCount = options.shard.count;
            run.candidates = plan->candidates;
            run.unmatchedSpecs = plan->unmatchedSpecs;
            run.startUnixMilliseconds = UnixMilliseconds();
            Runner::SchedulerEvents events;
            events.testFinished = [&](const TestResult &test) {
                console.TestFinished(test);
            };
            events.retrying
                = [&](const TestResult &test, const Attempt &attempt) {
                      console.Retrying(test, attempt);
                  };
            struct ScopedPropertyDatabase final
            {
                bool active = false;
                std::optional<std::string> previous;

                explicit ScopedPropertyDatabase(const Runner::Options &opts)
                {
                    if (!opts.inProcess || opts.propertyDatabase.empty())
                    {
                        return;
                    }
                    active = true;
                    const std::string existing
                        = Runner::ReadEnvironment("CATCH3_PROPERTY_DATABASE");
                    if (!existing.empty())
                    {
                        previous = existing;
                    }
#if defined(_WIN32)
                    _putenv_s("CATCH3_PROPERTY_DATABASE",
                              opts.propertyDatabase.c_str());
#else
                    setenv("CATCH3_PROPERTY_DATABASE",
                           opts.propertyDatabase.c_str(),
                           1);
#endif
                }

                ScopedPropertyDatabase(const ScopedPropertyDatabase &) = delete;
                ScopedPropertyDatabase &
                operator=(const ScopedPropertyDatabase &) = delete;

                ~ScopedPropertyDatabase()
                {
                    if (!active)
                    {
                        return;
                    }
#if defined(_WIN32)
                    _putenv_s("CATCH3_PROPERTY_DATABASE",
                              previous ? previous->c_str() : "");
#else
                    if (previous)
                    {
                        setenv("CATCH3_PROPERTY_DATABASE",
                               previous->c_str(),
                               1);
                    }
                    else
                    {
                        unsetenv("CATCH3_PROPERTY_DATABASE");
                    }
#endif
                }
            };
            const ScopedPropertyDatabase propertyDatabaseScope{ options };

            auto outcome = Runner::RunPlan(options,
                                           *plan,
                                           catalog,
                                           program.string(),
                                           programName,
                                           events);
            run.wallMicroseconds
                = std::chrono::duration_cast<std::chrono::microseconds>(
                      std::chrono::steady_clock::now() - started)
                      .count();
            run.workers = outcome.workers;
            run.tests = std::move(outcome.tests);
            for (auto &kept : plan->kept)
            {
                run.tests.push_back(std::move(kept));
            }
            run.notes = std::move(outcome.notes);
            bool coverageFailed = false;
            if (!options.coverageDirectory.empty())
            {
                auto coverage
                    = Runner::WriteCoverageReports(options.coverageDirectory,
                                                   run,
                                                   program.string(),
                                                   run.workers);
                for (auto &note : coverage.notes)
                {
                    run.notes.push_back(std::move(note));
                }
                // Like a report that could not be written, a coverage
                // failure makes the run fail when its tests passed.
                coverageFailed = !coverage.failures.empty();
                for (auto &failure : coverage.failures)
                {
                    run.notes.push_back(std::move(failure));
                }
            }

            const bool anyFailure
                = std::any_of(run.tests.begin(),
                              run.tests.end(),
                              [](const TestResult &test) {
                                  return IsFailure(test.outcome) || test.flaky;
                              });
            if (anyFailure)
            {
                ReadChangesOnce(options, catalog, changes, notes);
            }
            Runner::AnalysisInputs analysis;
            analysis.history = options.historyEnabled ? &history : nullptr;
            analysis.changes = changes ? &*changes : nullptr;
            analysis.plan = &*plan;
            analysis.program = program.string();
            analysis.changesSince = options.changesSince;
            Runner::Analyze(run, analysis);
            // A run that measured is filed under its commit, also when
            // nothing else needed Git.
            const bool measured = std::any_of(
                run.tests.begin(),
                run.tests.end(),
                [](const TestResult &test) {
                    return std::any_of(
                        test.attempts.begin(),
                        test.attempts.end(),
                        [](const Attempt &attempt) {
                            return !attempt.benchmarkReports.empty();
                        });
                });
            std::string commit = changes ? changes->commit : std::string{};
            if (measured && commit.empty())
            {
                commit = Runner::CurrentCommit(SourceDirectory(catalog));
            }
            console.Benchmarks().Use(std::move(*gate), commit);
            console.RunEnded(run);
            console.Benchmarks().Mark(run);

            // Include planning notes (such as selection and prioritization
            // summaries) in machine-readable reports without printing them a
            // second time to the console.
            if (!plan->notes.empty())
            {
                run.notes.insert(run.notes.begin(),
                                 plan->notes.begin(),
                                 plan->notes.end());
            }

            const bool reportMissing = !WriteReports(options, run)
                                       || coverageFailed || !console.Ok();
            if (options.historyEnabled)
            {
                SaveHistory(historyFile,
                            run,
                            commit,
                            binaryFingerprint,
                            plan->fingerprints,
                            console.Benchmarks().History());
            }
            if (!guard.empty())
            {
                std::error_code error;
                std::filesystem::remove(guard, error);
            }

            if (outcome.infrastructureFailed)
            {
                return Catch::UnspecifiedErrorExitCode;
            }
            if (!run.unmatchedSpecs.empty() && options.warnUnmatchedSpecs)
            {
                return Catch::UnmatchedTestSpecExitCode;
            }
            return ExitCodeOf(options,
                              run,
                              reportMissing,
                              console.Benchmarks().Regressed());
        }
    } // namespace

    int
    RunTests(const std::vector<std::string> &arguments)
    {
        return Run(arguments);
    }

    void
    PrintHelp(const std::string &programName)
    {
        std::fputs(Runner::HelpText(programName).c_str(), stdout);
    }
} // namespace Progmasoft::Catch3
