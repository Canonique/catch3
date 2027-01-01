// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later

// The modes that run no test of this binary: `--import`, `--approve` and
// `--mutate`.

#include <Canonique/Runner/ApprovalPromotion.hpp>
#include <Canonique/Runner/Mutation.hpp>
#include <Progmasoft/Catch3/Session.hpp>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <map>
#include <system_error>

#include "Analysis.hpp"
#include "Console.hpp"
#include "Files.hpp"
#include "Git.hpp"
#include "ResultImport.hpp"
#include "RunnerParts.hpp"

namespace Progmasoft::Catch3::Runner::Cli
{
    /// Reports of other frameworks: `--import`. What they say goes
    /// through the analysis, the history and the reports of a run.
    int
    Import(const Runner::Options &options,
           const std::filesystem::path &program,
           const std::string &programName)
    {
        std::vector<TestResult> imported;
        for (const auto &file : options.importFiles)
        {
            auto text = Runner::ReadFile(file);
            if (!text)
            {
                PrintError(text.GetError().Message());
                return Catch::UnspecifiedErrorExitCode;
            }
            auto tests = Runner::ParseImport(
                *text,
                options.importFormat,
                std::filesystem::path{ file }.generic_string());
            if (!tests)
            {
                PrintError(tests.GetError().Context(file).Message());
                return Catch::UnspecifiedErrorExitCode;
            }
            imported.insert(imported.end(),
                            std::make_move_iterator(tests->begin()),
                            std::make_move_iterator(tests->end()));
        }

        const std::filesystem::path historyFile
            = HistoryFileOf(options, program, programName);
        Runner::History history;
        RunResult run;
        run.binary
            = options.importName.empty() ? "imported" : options.importName;
        if (options.historyEnabled)
        {
            auto loaded = Runner::History::Load(historyFile);
            if (loaded)
            {
                history = std::move(*loaded);
            }
            else
            {
                run.notes.push_back("the history could not be read: "
                                    + loaded.GetError().Message());
            }
        }

        run.tests = Runner::MergeImported(std::move(imported));
        run.candidates = run.tests.size();
        run.startUnixMilliseconds = UnixMilliseconds();
        std::error_code here;
        const std::string revision
            = options.importRevision.empty()
                  ? Runner::CurrentCommit(
                        std::filesystem::current_path(here))
                  : options.importRevision;
        // Only the person importing knows that two reports tested the
        // same thing: a checkout can have edits, or be another one.
        std::map<std::string, std::string> fingerprints;
        for (auto &test : run.tests)
        {
            run.wallMicroseconds += test.DurationMicroseconds();
            if (!options.importRevision.empty())
            {
                fingerprints[test.id] = options.importRevision;
            }
            const Runner::TestHistory *past = history.Find(test.id);
            test.quarantined
                = options.quarantine != Runner::QuarantineMode::kOff
                  && past != nullptr && past->quarantine.has_value();
        }

        Runner::AnalysisInputs analysis;
        analysis.history = options.historyEnabled ? &history : nullptr;
        Runner::Analyze(run, analysis);

        Runner::ConsoleReport console{ options, stdout };
        console.ImportStarting(run.tests.size(),
                               options.importFiles.size());
        for (const auto &test : run.tests)
        {
            console.TestFinished(test);
        }
        console.RunEnded(run);

        const bool reportMissing = !WriteReports(options, run);
        if (options.historyEnabled)
        {
            SaveHistory(historyFile, run, revision, {}, fingerprints);
        }
        return ExitCodeOf(options, run, reportMissing);
    }

    int
    Approve(const Runner::Options &options)
    {
        const std::filesystem::path directory
            = options.approveDirectory.empty()
                  ? std::filesystem::path{ "." }
                  : std::filesystem::path{ options.approveDirectory };
        namespace Approval = ::Canonique::Catch3::Runner;
        // path::string() throws on Windows for names the code page lacks.
        using ::Canonique::Catch3::Detail::PathText;
        const auto result
            = Approval::ApproveReceivedFiles(directory,
                                             options.approveDryRun);
        for (const auto &entry : result.promoted)
        {
            std::printf("%s: %s -> %s\n",
                        result.dryRun ? "would approve" : "approved",
                        PathText(entry.received).c_str(),
                        PathText(entry.approved).c_str());
        }
        for (const auto &error : result.errors)
        {
            PrintError(error.message);
        }
        if (result.promoted.empty() && result.Succeeded())
        {
            std::printf("0 pending approval file(s) found under '%s'\n",
                        PathText(directory).c_str());
        }
        else if (!result.promoted.empty())
        {
            std::printf("%zu approval file(s) %s\n",
                        result.promoted.size(),
                        result.dryRun ? "would be promoted" : "promoted");
        }
        return result.Succeeded() ? 0 : Catch::UnspecifiedErrorExitCode;
    }

    int
    Mutate(const Runner::Options &options,
           const std::filesystem::path &program)
    {
        namespace Mutation = ::Canonique::Catch3::Runner;
        std::optional<Mutation::CoverageImpactMap> coverageMap;
        if (!LoadCoverageMapIfRequested(options, coverageMap))
        {
            return Catch::UnspecifiedErrorExitCode;
        }
        std::optional<Runner::Changes> changes;
        if (options.selection == Runner::Selection::kChanged)
        {
            std::error_code cwdError;
            std::filesystem::path searchDir
                = std::filesystem::current_path(cwdError);
            if (!options.mutateTargets.empty())
            {
                const std::filesystem::path first{
                    options.mutateTargets.front()
                };
                std::error_code statusError;
                if (std::filesystem::is_directory(first, statusError)
                    && !statusError)
                {
                    searchDir = first;
                }
                else if (first.has_parent_path())
                {
                    searchDir = first.parent_path();
                }
            }
            auto read
                = Runner::ReadChanges(searchDir, options.changesSince);
            if (!read)
            {
                PrintError(read.GetError().Message());
                return Catch::UnspecifiedErrorExitCode;
            }
            changes = std::move(*read);
        }

        Mutation::MutationOptions mutationOptions;
        for (const auto &target : options.mutateTargets)
        {
            mutationOptions.targets.emplace_back(target);
        }
        std::error_code here;
        mutationOptions.workingDirectory
            = std::filesystem::current_path(here);
        mutationOptions.buildCommand = options.mutateBuildCommand;
        mutationOptions.testBinary = program;
        mutationOptions.coverageMap = coverageMap ? &*coverageMap : nullptr;
        mutationOptions.changedLines
            = changes ? &changes->lineChanges : nullptr;
        mutationOptions.limit = options.mutateLimit;
        mutationOptions.timeout = options.mutateTimeout;
        mutationOptions.dryRun = options.mutateDryRun;

        const auto report = Mutation::RunMutationTesting(mutationOptions);
        for (const auto &error : report.errors)
        {
            PrintError(error);
        }
        std::fputs(Mutation::FormatMutationSummary(report).c_str(), stdout);
        if (!options.mutateJsonPath.empty())
        {
            if (auto status = Runner::WriteFileAtomically(
                    options.mutateJsonPath,
                    Mutation::FormatMutationJson(report));
                !status)
            {
                PrintError(status.GetError().Message());
                return Catch::UnspecifiedErrorExitCode;
            }
        }
        if (!report.Succeeded())
        {
            return Catch::UnspecifiedErrorExitCode;
        }
        if (!report.dryRun && report.survived > 0)
        {
            return Catch::TestFailureExitCode;
        }
        return 0;
    }
} // namespace Progmasoft::Catch3::Runner::Cli
