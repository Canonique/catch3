// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Runner/ApprovalPromotion.hpp>
#include <Canonique/Runner/Mutation.hpp>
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
#include <Progmasoft/Catch3/XmlWriter.hpp>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iterator>
#include <map>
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
#include "ResultsJson.hpp"
#include "Scheduler.hpp"

namespace Progmasoft::Catch3
{
    namespace
    {
        using Runner::JsonValue;

        void
        PrintError(const std::string &message)
        {
            std::fprintf(stderr, "error: %s\n", message.c_str());
        }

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

        JsonValue
        Strings(const std::vector<std::string> &values)
        {
            JsonValue array = JsonValue::Array();
            for (const auto &value : values)
            {
                array.Append(value);
            }
            return array;
        }

        /// The discovery protocol: what `--list=json` prints. Its shape is
        /// fixed for a given version; IDE adapters and CMake read it.
        std::string
        ListJson(const Runner::Catalog &catalog,
                 const std::vector<std::size_t> &matched,
                 const std::string &programName)
        {
            JsonValue list = JsonValue::Object();
            list.Set("format", "catch3-tests");
            list.Set("version", 1);
            list.Set("binary", programName);
            list.Set("catch3", kVersion);
            JsonValue tests = JsonValue::Array();
            for (const std::size_t index : matched)
            {
                const auto &entry = catalog.Tests()[index];
                JsonValue test = JsonValue::Object();
                test.Set("id", entry.key);
                test.Set("name", entry.name);
                test.Set("className", entry.className);
                test.Set("file", entry.file);
                test.Set("line", entry.line);
                test.Set("tags", Strings(entry.tags));
                test.Set("hidden", entry.hidden);
                test.Set("serial", entry.serial);
                test.Set("isolated", entry.isolated);
                test.Set("quarantined", entry.quarantined);
                test.Set("resources", Strings(entry.resources));
                test.Set("dependsOn", Strings(entry.dependsOn));
                if (entry.timeout)
                {
                    test.Set("timeoutSeconds",
                             static_cast<double>(entry.timeout->count())
                                 / 1000.0);
                }
                if (entry.retries)
                {
                    test.Set("retries", *entry.retries);
                }
                tests.Append(std::move(test));
            }
            list.Set("tests", std::move(tests));
            return list.ToPrettyString();
        }

        int
        List(const Runner::Options &options,
             const Runner::Catalog &catalog,
             const std::vector<std::size_t> &matched,
             const std::string &programName)
        {
            if (options.mode == Runner::Mode::kListTags)
            {
                std::map<std::string, std::size_t> counts;
                for (const std::size_t index : matched)
                {
                    for (const auto &tag : catalog.Tests()[index].tags)
                    {
                        ++counts[tag];
                    }
                }
                for (const auto &[tag, count] : counts)
                {
                    std::printf("%6zu  [%s]\n", count, tag.c_str());
                }
                std::printf("%zu tag(s)\n", counts.size());
                return 0;
            }
            switch (options.listFormat)
            {
                case Runner::ListFormat::kJson:
                    std::fputs(ListJson(catalog, matched, programName).c_str(),
                               stdout);
                    break;
                case Runner::ListFormat::kNames:
                {
                    std::string out;
                    out.reserve(matched.size() * 32);
                    for (const std::size_t index : matched)
                    {
                        out.append(catalog.Tests()[index].name);
                        out.push_back('\n');
                    }
                    if (!out.empty())
                    {
                        std::fwrite(out.data(), 1, out.size(), stdout);
                    }
                    break;
                }
                case Runner::ListFormat::kText:
                    for (const std::size_t index : matched)
                    {
                        const auto &entry = catalog.Tests()[index];
                        std::string tags;
                        for (const auto &tag : entry.tags)
                        {
                            tags += "[" + tag + "]";
                        }
                        std::printf("%s\n    %s:%zu\n",
                                    entry.name.c_str(),
                                    entry.file.c_str(),
                                    entry.line);
                        if (!tags.empty())
                        {
                            std::printf("    %s\n", tags.c_str());
                        }
                    }
                    std::printf("%zu matching test(s)\n", matched.size());
                    break;
            }
            return 0;
        }

        std::string
        FormatMicroseconds(std::int64_t microseconds)
        {
            char buffer[32];
            std::snprintf(buffer,
                          sizeof(buffer),
                          "%.3f s",
                          static_cast<double>(microseconds) / 1e6);
            return buffer;
        }

        /// What the history says about the tests: `--analytics`.
        int
        Analytics(const Runner::Options &options,
                  const Runner::History &history,
                  const std::filesystem::path &file)
        {
            struct Row
            {
                std::string key;
                double failureRate = 0.0;
                std::size_t runs = 0;
                std::size_t flakyEvents = 0;
                std::int64_t median = 0;
                std::int64_t recentMedian = 0;
                std::int64_t olderMedian = 0;
                std::string quarantine;
            };
            std::vector<Row> rows;
            for (const auto &[key, test] : history.Tests())
            {
                Row row;
                row.key = key;
                std::size_t failures = 0;
                std::vector<std::int64_t> recent;
                std::vector<std::int64_t> older;
                std::size_t position = 0;
                for (auto record = test.records.rbegin();
                     record != test.records.rend();
                     ++record, ++position)
                {
                    ++row.runs;
                    failures += IsFailure(record->outcome) ? 1 : 0;
                    if (record->outcome == Outcome::kPassed)
                    {
                        (position < 5 ? recent : older)
                            .push_back(record->durationMicroseconds);
                    }
                }
                const auto median = [](std::vector<std::int64_t> values) {
                    if (values.empty())
                    {
                        return std::int64_t{ 0 };
                    }
                    std::sort(values.begin(), values.end());
                    return values[values.size() / 2];
                };
                row.failureRate = row.runs == 0
                                      ? 0.0
                                      : static_cast<double>(failures)
                                            / static_cast<double>(row.runs);
                row.flakyEvents = test.FlakyEvents(20);
                row.median = test.DurationPercentile(0.5).value_or(0);
                row.recentMedian = median(recent);
                row.olderMedian = median(older);
                if (test.quarantine)
                {
                    row.quarantine = test.quarantine->reason;
                }
                rows.push_back(std::move(row));
            }
            const auto top = [&](auto key, std::size_t count) {
                std::vector<const Row *> ordered;
                ordered.reserve(rows.size());
                for (const auto &row : rows)
                {
                    ordered.push_back(&row);
                }
                std::stable_sort(ordered.begin(),
                                 ordered.end(),
                                 [&](const Row *left, const Row *right) {
                                     return key(*left) > key(*right);
                                 });
                ordered.resize(std::min(count, ordered.size()));
                return ordered;
            };
            const auto flaky = top(
                [](const Row &row) {
                    return static_cast<double>(row.flakyEvents);
                },
                10);
            const auto failing = top(
                [](const Row &row) {
                    return row.failureRate;
                },
                10);
            const auto slowest = top(
                [](const Row &row) {
                    return static_cast<double>(row.median);
                },
                10);
            const auto slower = top(
                [](const Row &row) {
                    return row.olderMedian > 0
                               ? static_cast<double>(row.recentMedian)
                                     / static_cast<double>(row.olderMedian)
                               : 0.0;
                },
                10);

            if (options.analyticsJson)
            {
                JsonValue report = JsonValue::Object();
                report.Set("format", "catch3-analytics");
                report.Set("version", 1);
                report.Set("runs", history.Runs().size());
                report.Set("tests", rows.size());
                JsonValue tests = JsonValue::Array();
                for (const auto &row : rows)
                {
                    JsonValue item = JsonValue::Object();
                    item.Set("id", row.key);
                    item.Set("runs", row.runs);
                    item.Set("failureRate", row.failureRate);
                    item.Set("flakyEvents", row.flakyEvents);
                    item.Set("medianMicroseconds", row.median);
                    item.Set("recentMedianMicroseconds", row.recentMedian);
                    item.Set("olderMedianMicroseconds", row.olderMedian);
                    if (!row.quarantine.empty())
                    {
                        item.Set("quarantine", row.quarantine);
                    }
                    tests.Append(std::move(item));
                }
                report.Set("tests", std::move(tests));
                std::fputs(report.ToPrettyString().c_str(), stdout);
                return 0;
            }
            std::printf("history: %s\n%zu run(s), %zu test(s)\n",
                        file.string().c_str(),
                        history.Runs().size(),
                        rows.size());
            std::printf("\nflaky (last 20 runs):\n");
            for (const Row *row : flaky)
            {
                if (row->flakyEvents > 0)
                {
                    std::printf("  %3zu  %s\n",
                                row->flakyEvents,
                                row->key.c_str());
                }
            }
            std::printf("\nin quarantine:\n");
            for (const auto &row : rows)
            {
                if (!row.quarantine.empty())
                {
                    std::printf("  %s: %s\n",
                                row.key.c_str(),
                                row.quarantine.c_str());
                }
            }
            std::printf("\nfailing most often:\n");
            for (const Row *row : failing)
            {
                if (row->failureRate > 0.0)
                {
                    std::printf("  %3.0f%%  %s\n",
                                row->failureRate * 100.0,
                                row->key.c_str());
                }
            }
            std::printf("\nslowest (median):\n");
            for (const Row *row : slowest)
            {
                std::printf("  %10s  %s\n",
                            FormatMicroseconds(row->median).c_str(),
                            row->key.c_str());
            }
            std::printf(
                "\ngetting slower (last 5 runs against the 15 before):\n");
            for (const Row *row : slower)
            {
                if (row->olderMedian > 0
                    && row->recentMedian > row->olderMedian * 3 / 2)
                {
                    std::printf("  %10s -> %-10s  %s\n",
                                FormatMicroseconds(row->olderMedian).c_str(),
                                FormatMicroseconds(row->recentMedian).c_str(),
                                row->key.c_str());
                }
            }
            return 0;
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
                    const std::map<std::string, std::string> &fingerprints)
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
                   bool reportMissing)
        {
            const bool quarantineCounts
                = options.quarantine == Runner::QuarantineMode::kReport;
            bool failed = false;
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

        bool
        ResolveListSelection(
            const Runner::Options &options,
            const Runner::Catalog &catalog,
            const std::filesystem::path &historyFile,
            const Canonique::Catch3::Runner::CoverageImpactMap *coverageMap,
            std::optional<Runner::Changes> &changes,
            std::vector<std::size_t> &matched,
            std::vector<std::string> &notes)
        {
            if (options.shard.count <= 1
                && options.selection == Runner::Selection::kAll)
            {
                return true;
            }
            // A shard or selection lists the tests it would run, dependencies
            // included, in registration order.
            Runner::History listHistory;
            const bool needsHistory
                = options.historyEnabled
                  && (options.selection == Runner::Selection::kFailed
                      || options.selection == Runner::Selection::kNew
                      || options.selection == Runner::Selection::kSmart);
            if (needsHistory)
            {
                if (auto loaded = Runner::History::Load(historyFile))
                {
                    listHistory = std::move(*loaded);
                }
            }
            if (options.selection == Runner::Selection::kChanged
                || options.selection == Runner::Selection::kSmart)
            {
                ReadChangesOnce(options, catalog, changes, notes);
            }
            Runner::PlanInputs inputs;
            inputs.catalog = &catalog;
            inputs.matched = matched;
            inputs.history = needsHistory ? &listHistory : nullptr;
            inputs.changes = changes ? &*changes : nullptr;
            inputs.coverageMap = coverageMap;
            Runner::Options listing = options;
            listing.order = Runner::Order::kDeclared;
            auto plan = Runner::MakePlan(listing, inputs);
            if (!plan)
            {
                PrintError(plan.GetError().Message());
                return false;
            }
            // Write Git errors and selection summaries to stderr so stdout
            // stays machine-readable for --list=names and --list=json while
            // never hiding a narrowed or failed selection.
            for (const auto &note : notes)
            {
                std::fprintf(stderr, "note: %s\n", note.c_str());
            }
            for (const auto &note : plan->notes)
            {
                std::fprintf(stderr, "note: %s\n", note.c_str());
            }
            matched.clear();
            for (const auto &test : plan->tests)
            {
                matched.push_back(test.entry->index);
            }
            std::sort(matched.begin(), matched.end());
            return true;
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
            console.RunEnded(run);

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
                            changes ? changes->commit : std::string{},
                            binaryFingerprint,
                            plan->fingerprints);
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
            return ExitCodeOf(options, run, reportMissing);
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
