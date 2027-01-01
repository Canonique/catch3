// Copyright (c) 2026 Progmasoft.
// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// What the modes of the runner share: where the history is, the reports
// and the exit status of a run, and what a plan reads first.

#include <Progmasoft/Catch3/Session.hpp>
#include <Progmasoft/Catch3/XmlWriter.hpp>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <system_error>

#include "Console.hpp"
#include "Files.hpp"
#include "Process.hpp"
#include "ResultsJson.hpp"
#include "RunnerParts.hpp"

namespace Progmasoft::Catch3::Runner::Cli
{
    void
    PrintError(const std::string &message)
    {
        std::fprintf(stderr, "error: %s\n", message.c_str());
    }

    std::filesystem::path
    HistoryDirectory(const Runner::Options &options,
                     const std::filesystem::path &program)
    {
        if (!options.historyDirectory.empty())
        {
            return options.historyDirectory;
        }
        std::string fromEnvironment
            = Runner::ReadEnvironment("CATCH3_HISTORY");
        if (!fromEnvironment.empty())
        {
            return fromEnvironment;
        }
        return program.parent_path() / ".catch3";
    }

    std::filesystem::path
    SourceDirectory(const Runner::Catalog &catalog)
    {
        for (const auto &entry : catalog.Tests())
        {
            const std::filesystem::path file{ entry.file };
            if (file.is_absolute())
            {
                return file.parent_path();
            }
        }
        std::error_code error;
        return std::filesystem::current_path(error);
    }

    std::int64_t
    UnixMilliseconds()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
            .count();
    }

    /// Writes the reports that were asked for. One that is missing would
    /// let a build server miss the run, so it fails the run.
    bool
    WriteReports(const Runner::Options &options, const RunResult &run)
    {
        bool written = true;
        const auto write = [&](const std::string &path,
                               const std::string &contents) {
            if (auto status = Runner::WriteFileAtomically(path, contents);
                !status)
            {
                PrintError(status.GetError().Message());
                written = false;
            }
        };
        if (!options.junitPath.empty())
        {
            write(options.junitPath, JUnitXmlWriter::ToString(run));
        }
        if (!options.jsonPath.empty())
        {
            write(options.jsonPath, Runner::ToJson(run).ToPrettyString());
        }
        if (!options.tracePath.empty())
        {
            write(options.tracePath, Runner::TraceJson(run));
        }
        return written;
    }

    void
    SaveHistory(const std::filesystem::path &file,
                const RunResult &run,
                const std::string &commit,
                const std::string &binaryFingerprint,
                const std::map<std::string, std::string> &fingerprints,
                std::vector<Runner::BenchTimeRecord> benchmarks)
    {
        if (run.tests.empty())
        {
            return;
        }
        Runner::RunRecord record;
        record.unixMilliseconds = run.startUnixMilliseconds;
        record.commit = commit;
        record.binaryFingerprint = binaryFingerprint;
        record.seed = run.seed;
        record.tests = run.tests.size();
        record.wallMicroseconds = run.wallMicroseconds;
        for (const auto &test : run.tests)
        {
            record.failed += test.FailsRun() ? 1 : 0;
        }
        record.benchmarks = std::move(benchmarks);
        auto committed
            = Runner::History::Commit(file, run, record, fingerprints, {});
        if (!committed)
        {
            std::fprintf(stderr,
                         "warning: the history was not saved: %s\n",
                         committed.GetError().Message().c_str());
        }
    }

    int
    ExitCodeOf(const Runner::Options &options,
               const RunResult &run,
               bool reportMissing,
               bool regressed)
    {
        const bool quarantineCounts
            = options.quarantine == Runner::QuarantineMode::kReport;
        bool failed = regressed;
        std::size_t ran = 0;
        std::size_t skipped = 0;
        for (const auto &test : run.tests)
        {
            if (test.outcome != Outcome::kUpToDate)
            {
                ++ran;
            }
            skipped += test.outcome == Outcome::kSkipped ? 1 : 0;
            failed = failed || test.FailsRun()
                     || (quarantineCounts && test.quarantined
                         && IsFailure(test.outcome));
        }
        if (failed)
        {
            return Catch::TestFailureExitCode;
        }
        if (reportMissing)
        {
            return Catch::UnspecifiedErrorExitCode;
        }
        if (run.tests.empty() && !options.allowNoTests)
        {
            return Catch::NoTestsRunExitCode;
        }
        if (ran > 0 && skipped == ran && !options.allowNoTests)
        {
            return Catch::AllTestsSkippedExitCode;
        }
        return 0;
    }

    /// The file results are remembered in.
    std::filesystem::path
    HistoryFileOf(const Runner::Options &options,
                  const std::filesystem::path &program,
                  const std::string &programName)
    {
        std::string name = programName;
        if (options.mode == Runner::Mode::kImport
            || (options.mode == Runner::Mode::kAnalytics
                && !options.importName.empty()))
        {
            name = options.importName.empty() ? "imported"
                                              : options.importName;
        }
        return Runner::HistoryFile(HistoryDirectory(options, program),
                                   name);
    }

    bool
    LoadCoverageMapIfRequested(
        const Runner::Options &options,
        std::optional<Canonique::Catch3::Runner::CoverageImpactMap> &out)
    {
        if (options.coverageMap.empty())
        {
            return true;
        }
        auto loaded = Canonique::Catch3::Runner::LoadCoverageImpactMap(
            options.coverageMap);
        if (!loaded.Succeeded())
        {
            PrintError(loaded.error);
            return false;
        }
        out = std::move(loaded.map);
        return true;
    }

    void
    ReadChangesOnce(const Runner::Options &options,
                    const Runner::Catalog &catalog,
                    std::optional<Runner::Changes> &changes,
                    std::vector<std::string> &notes)
    {
        if (changes)
        {
            return;
        }
        auto read = Runner::ReadChanges(SourceDirectory(catalog),
                                        options.changesSince);
        if (read)
        {
            changes = std::move(*read);
        }
        else if (options.selection == Runner::Selection::kChanged
                 || options.selection == Runner::Selection::kSmart)
        {
            notes.push_back(read.GetError().Message());
        }
    }
} // namespace Progmasoft::Catch3::Runner::Cli
