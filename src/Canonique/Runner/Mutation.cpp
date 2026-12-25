// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Detail/PathText.hpp>
#include <Canonique/Runner/Mutation.hpp>
#include <Progmasoft/Runner/Files.hpp>
#include <Progmasoft/Runner/Json.hpp>
#include <Progmasoft/Runner/Process.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <iterator>
#include <map>
#include <set>
#include <system_error>
#include <thread>
#include <utility>

namespace Canonique::Catch3::Runner
{
    namespace
    {
        using Detail::PathText;
        using Progmasoft::Catch3::Runner::ChildOptions;
        using Progmasoft::Catch3::Runner::ChildProcess;
        using Progmasoft::Catch3::Runner::ExitStatus;
        using Progmasoft::Catch3::Runner::JsonValue;
        using Progmasoft::Catch3::Runner::PipeReader;
        using Progmasoft::Catch3::Runner::ReadFile;
        using Progmasoft::Catch3::Runner::UniqueName;
        using Progmasoft::Catch3::Runner::WriteFileAtomically;

        constexpr std::size_t kMaxCapturedDetailBytes = 4096;
        constexpr int kCatchTestFailureExitCode = 42;

        // NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables):
        // async-signal-safe interrupt flag
        volatile std::sig_atomic_t gMutationInterrupted = 0;

        extern "C"
        {
            static void
            HandleMutationSignal(int /*signalNumber*/) noexcept
            {
                gMutationInterrupted = 1;
            }
        }

        /// Scoped signal handler guard for SIGINT/SIGTERM that sets the
        /// async-signal-safe interrupt flag and restores previous handlers on
        /// scope exit.
        class ScopedInterruptGuard final
        {
        public:
            ScopedInterruptGuard() noexcept
                : previousSigInt_{ std::signal(SIGINT, HandleMutationSignal) }
                , previousSigTerm_{ std::signal(SIGTERM, HandleMutationSignal) }
            {
                gMutationInterrupted = 0;
            }

            ScopedInterruptGuard(const ScopedInterruptGuard &) = delete;
            ScopedInterruptGuard &
            operator=(const ScopedInterruptGuard &) = delete;

            ~ScopedInterruptGuard()
            {
                (void)std::signal(SIGINT, previousSigInt_);
                (void)std::signal(SIGTERM, previousSigTerm_);
                gMutationInterrupted = 0;
            }

        private:
            void (*previousSigInt_)(int) = SIG_DFL;
            void (*previousSigTerm_)(int) = SIG_DFL;
        };

        struct CleanupFile final
        {
            std::filesystem::path path;
            bool active = false;

            void
            Activate() noexcept
            {
                active = true;
            }

            ~CleanupFile()
            {
                if (active)
                {
                    std::error_code ec;
                    std::filesystem::remove(path, ec);
                }
            }
        };

        bool
        IsCppSourceExtension(const std::filesystem::path &path)
        {
            std::string ext = path.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](char ch) {
                return static_cast<char>(
                    std::tolower(static_cast<unsigned char>(ch)));
            });
            constexpr std::array<std::string_view, 9> kExtensions = {
                ".c",  ".cc",  ".cpp", ".cxx", ".h",
                ".hh", ".hpp", ".hxx", ".inl",
            };
            return std::find(kExtensions.begin(), kExtensions.end(), ext)
                   != kExtensions.end();
        }

        /// RAII guard guaranteeing a mutated file is restored to its exact
        /// original bytes on scope exit unless an external concurrent edit
        /// modified the file on disk.
        class FileRestoreGuard final
        {
        public:
            FileRestoreGuard(std::filesystem::path path,
                             std::string originalContents)
                : path_{ std::move(path) }
                , original_{ std::move(originalContents) }
            {}

            FileRestoreGuard(const FileRestoreGuard &) = delete;
            FileRestoreGuard &
            operator=(const FileRestoreGuard &) = delete;

            ~FileRestoreGuard()
            {
                std::string ignoredError;
                (void)Restore(ignoredError);
            }

            bool
            Restore(std::string &errorOut)
            {
                if (!dirty_)
                {
                    return true;
                }
                const auto current = ReadFile(path_);
                if (current && *current != expectedMutated_
                    && *current != original_)
                {
                    dirty_ = false;
                    errorOut = "source file '" + PathText(path_)
                               + "' was modified externally during mutation; "
                                 "refusing to overwrite";
                    return false;
                }
                const auto status = WriteFileAtomically(path_, original_);
                if (status)
                {
                    dirty_ = false;
                    return true;
                }
                errorOut = "failed to restore original file '" + PathText(path_)
                           + "': " + status.GetError().Message();
                return false;
            }

            void
            MarkDirty(std::string expectedMutated) noexcept
            {
                expectedMutated_ = std::move(expectedMutated);
                dirty_ = true;
            }

        private:
            std::filesystem::path path_;
            std::string original_;
            std::string expectedMutated_;
            bool dirty_ = false;
        };

        void
        DrainPipe(const PipeReader &reader, std::string &output)
        {
            char buffer[2048];
            while (true)
            {
                const auto read = reader.Read(buffer, sizeof(buffer));
                if (read <= 0)
                {
                    break;
                }
                if (output.size() < kMaxCapturedDetailBytes)
                {
                    const auto remaining
                        = kMaxCapturedDetailBytes - output.size();
                    output.append(
                        buffer,
                        std::min<std::size_t>(static_cast<std::size_t>(read),
                                              remaining));
                }
            }
        }

        struct ProcessRunResult final
        {
            bool started = false;
            bool timedOut = false;
            bool interrupted = false;
            ExitStatus status;
            std::string combinedOutput;
            std::string startError;
        };

        ProcessRunResult
        RunProcessWithTimeout(const ChildOptions &options,
                              std::chrono::milliseconds timeout,
                              const std::function<bool()> &isInterrupted)
        {
            ProcessRunResult result;
            if (isInterrupted && isInterrupted())
            {
                result.interrupted = true;
                return result;
            }
            auto started = ChildProcess::Start(options);
            if (!started)
            {
                result.startError = started.GetError().Message();
                return result;
            }
            result.started = true;
            ChildProcess &child = **started;
            child.Input().Close();

            std::string outText;
            std::string errText;
            std::thread outThread([&] {
                DrainPipe(child.Output(), outText);
            });
            std::thread errThread([&] {
                DrainPipe(child.Errors(), errText);
            });

            const bool hasTimeout = timeout.count() > 0;
            const auto startedAt = std::chrono::steady_clock::now();
            while (true)
            {
                if (isInterrupted && isInterrupted())
                {
                    result.interrupted = true;
                    child.Kill();
                    result.status = child.Wait();
                    break;
                }
                auto slice = std::chrono::milliseconds{ 25 };
                if (hasTimeout)
                {
                    const auto elapsed
                        = std::chrono::steady_clock::now() - startedAt;
                    if (elapsed >= timeout)
                    {
                        result.timedOut = true;
                        child.Kill();
                        result.status = child.Wait();
                        break;
                    }
                    const auto remaining
                        = std::chrono::duration_cast<std::chrono::milliseconds>(
                            timeout - elapsed);
                    slice = std::min(
                        slice,
                        std::max(std::chrono::milliseconds{ 1 }, remaining));
                }
                if (const auto status = child.WaitFor(slice))
                {
                    result.status = *status;
                    break;
                }
            }

            outThread.join();
            errThread.join();
            result.combinedOutput = outText;
            if (!errText.empty())
            {
                if (!result.combinedOutput.empty())
                {
                    result.combinedOutput += '\n';
                }
                result.combinedOutput += errText;
            }
            return result;
        }

        ProcessRunResult
        RunShellCommand(const std::string &command,
                        const std::filesystem::path &workingDirectory,
                        const std::function<bool()> &isInterrupted)
        {
            ChildOptions options;
            options.workingDirectory = workingDirectory;
            options.searchPath = true;
#if defined(_WIN32)
            // Execute via a temporary .cmd batch file so CreateProcess argument
            // quoting never mangles embedded double-quotes inside `command`.
            std::error_code tempError;
            const auto tempDir
                = std::filesystem::temp_directory_path(tempError);
            const auto scriptPath
                = tempDir / ("catch3-mutate-build-" + UniqueName() + ".cmd");
            const auto wrote
                = WriteFileAtomically(scriptPath,
                                      "@echo off\r\n" + command + "\r\n");
            if (!wrote)
            {
                ProcessRunResult failed;
                failed.startError = wrote.GetError().Message();
                return failed;
            }
            const CleanupFile cleanup{ scriptPath, true };
            options.arguments = { "cmd.exe", "/D", "/C", scriptPath.string() };
            return RunProcessWithTimeout(options,
                                         std::chrono::milliseconds{ 0 },
                                         isInterrupted);
#else
            options.arguments = { "/bin/sh", "-c", command };
            return RunProcessWithTimeout(options,
                                         std::chrono::milliseconds{ 0 },
                                         isInterrupted);
#endif
        }

        std::string
        FirstNonEmptyLine(std::string_view text)
        {
            std::size_t start = 0;
            while (start < text.size())
            {
                auto end = text.find('\n', start);
                if (end == std::string_view::npos)
                {
                    end = text.size();
                }
                std::string_view line = text.substr(start, end - start);
                while (!line.empty()
                       && (line.back() == '\r' || line.back() == ' '
                           || line.back() == '\t'))
                {
                    line.remove_suffix(1);
                }
                while (!line.empty()
                       && (line.front() == ' ' || line.front() == '\t'))
                {
                    line.remove_prefix(1);
                }
                if (!line.empty())
                {
                    return std::string{ line };
                }
                start = end < text.size() ? end + 1 : end;
            }
            return {};
        }

        void
        CollectTargetFiles(const std::vector<std::filesystem::path> &targets,
                           std::vector<std::filesystem::path> &files,
                           std::vector<std::string> &errors)
        {
            std::set<std::filesystem::path> seen;
            for (const auto &target : targets)
            {
                if (target.empty())
                {
                    errors.emplace_back("mutation target path cannot be empty");
                    continue;
                }
                std::error_code error;
                const auto status
                    = std::filesystem::symlink_status(target, error);
                if (error
                    || status.type() == std::filesystem::file_type::not_found)
                {
                    errors.push_back("mutation target '" + PathText(target)
                                     + "' does not exist");
                    continue;
                }
                if (status.type() == std::filesystem::file_type::symlink)
                {
                    errors.push_back("refusing to mutate symbolic link '"
                                     + PathText(target) + "'");
                    continue;
                }
                if (status.type() == std::filesystem::file_type::regular)
                {
                    if (seen.insert(target).second)
                    {
                        files.push_back(target);
                    }
                    continue;
                }
                if (status.type() != std::filesystem::file_type::directory)
                {
                    errors.push_back("mutation target '" + PathText(target)
                                     + "' is neither a regular file nor a "
                                       "directory");
                    continue;
                }

                std::vector<std::filesystem::path> pending{ target };
                while (!pending.empty())
                {
                    const auto dir = std::move(pending.back());
                    pending.pop_back();
                    std::error_code dirError;
                    std::filesystem::directory_iterator it(dir, dirError);
                    for (const std::filesystem::directory_iterator end;
                         !dirError && it != end;
                         it.increment(dirError))
                    {
                        std::error_code entryError;
                        const auto entryStatus = it->symlink_status(entryError);
                        if (entryError)
                        {
                            errors.push_back("failed to inspect '"
                                             + PathText(it->path())
                                             + "': " + entryError.message());
                            continue;
                        }
                        if (entryStatus.type()
                            == std::filesystem::file_type::directory)
                        {
                            pending.push_back(it->path());
                        }
                        else if (entryStatus.type()
                                     == std::filesystem::file_type::regular
                                 && IsCppSourceExtension(it->path())
                                 && seen.insert(it->path()).second)
                        {
                            files.push_back(it->path());
                        }
                    }
                    if (dirError)
                    {
                        errors.push_back("failed to scan '" + PathText(dir)
                                         + "': " + dirError.message());
                    }
                }
            }
            std::sort(files.begin(), files.end());
        }

        std::string
        FormatInputFileContents(const std::vector<std::string> &tests)
        {
            std::string contents;
            for (const auto &name : tests)
            {
                contents += '"';
                for (const char ch : name)
                {
                    if (ch == '\\' || ch == '"' || ch == ',' || ch == '['
                        || ch == ']' || ch == '*' || ch == '~')
                    {
                        contents += '\\';
                    }
                    contents += ch;
                }
                contents += "\"\n";
            }
            return contents;
        }
        /// Separates uncovered mutants (when a coverage map is active) into
        /// `report` and returns up to `limit` covered/eligible mutants to list
        /// or evaluate. Shared by dry-run and live execution paths.
        std::vector<MutantCandidate>
        SelectMutantsForRun(std::vector<MutantCandidate> &discovered,
                            bool hasCoverageMap,
                            std::size_t limit,
                            MutationReport &report)
        {
            std::vector<MutantCandidate> selected;
            for (auto &mutant : discovered)
            {
                if (hasCoverageMap && mutant.coveringTests.empty())
                {
                    ++report.noCoveringTests;
                    report.outcomes.push_back(
                        { std::move(mutant),
                          MutantStatus::kNoCoveringTests,
                          0,
                          "no covering test in coverage map" });
                    continue;
                }
                if (limit > 0 && selected.size() >= limit)
                {
                    break;
                }
                selected.push_back(std::move(mutant));
            }
            return selected;
        }

        std::vector<std::string>
        CollectUniqueCoveringTests(const std::vector<MutantCandidate> &mutants)
        {
            std::set<std::string> unique;
            std::for_each(mutants.begin(),
                          mutants.end(),
                          [&unique](const MutantCandidate &mutant) {
                              unique.insert(mutant.coveringTests.begin(),
                                            mutant.coveringTests.end());
                          });
            return { unique.begin(), unique.end() };
        }

        std::string
        FormatMutantHeader(std::string_view tag, const MutantCandidate &mutant)
        {
            return std::string{ tag } + " [" + mutant.id + "] "
                   + PathText(mutant.file) + ':' + std::to_string(mutant.line)
                   + ':' + std::to_string(mutant.column) + " ("
                   + std::string{ MutantKindName(mutant.kind) } + "): '"
                   + mutant.original + "' -> '" + mutant.replacement + '\'';
        }

        struct TestRunOutcome final
        {
            MutantStatus status = MutantStatus::kPending;
            std::string detail;
            bool infraError = false;
            bool interrupted = false;
        };

        bool
        RunMutationBuild(const MutationOptions &options,
                         const std::function<bool()> &isInterrupted,
                         bool allowInterrupt,
                         std::string &errorOut,
                         bool &interruptedOut)
        {
            interruptedOut = false;
            if (allowInterrupt && isInterrupted())
            {
                interruptedOut = true;
                return false;
            }
            if (options.callbacks.build)
            {
                return options.callbacks.build(errorOut);
            }
            const auto run = RunShellCommand(
                options.buildCommand,
                options.workingDirectory,
                allowInterrupt ? isInterrupted : std::function<bool()>{});
            if (run.interrupted)
            {
                interruptedOut = true;
                return false;
            }
            if (!run.started)
            {
                errorOut = run.startError;
                return false;
            }
            if (!run.status.Succeeded())
            {
                errorOut = FirstNonEmptyLine(run.combinedOutput);
                if (errorOut.empty())
                {
                    errorOut = run.status.Describe();
                }
                return false;
            }
            return true;
        }

        TestRunOutcome
        RunMutationTestBinary(const MutationOptions &options,
                              const MutantCandidate &mutant,
                              const std::function<bool()> &isInterrupted)
        {
            TestRunOutcome outcome;
            if (isInterrupted())
            {
                outcome.interrupted = true;
                return outcome;
            }
            if (options.callbacks.runTests)
            {
                outcome.status
                    = options.callbacks.runTests(mutant, outcome.detail);
                if (isInterrupted())
                {
                    outcome.interrupted = true;
                }
                return outcome;
            }
            std::error_code tempError;
            const auto tempDir
                = std::filesystem::temp_directory_path(tempError);
            const auto inputFile
                = tempDir / ("catch3-mutant-" + UniqueName() + ".input");
            CleanupFile cleanup{ inputFile, false };

            ChildOptions child;
            child.workingDirectory = options.workingDirectory;
            child.arguments.push_back(options.testBinary.string());
            child.arguments.emplace_back("--no-history");
            child.arguments.emplace_back("--retries=off");
            child.arguments.emplace_back("--fail-fast=1");
            child.arguments.emplace_back("--color=never");
            if (options.timeout.count() > 0)
            {
                const double seconds
                    = static_cast<double>(options.timeout.count()) / 1000.0;
                char buffer[32];
                std::snprintf(buffer, sizeof(buffer), "%.3f", seconds);
                child.arguments.push_back(std::string{ "--timeout=" } + buffer);
            }
            if (!mutant.coveringTests.empty())
            {
                const auto wrote = WriteFileAtomically(
                    inputFile,
                    FormatInputFileContents(mutant.coveringTests));
                if (!wrote)
                {
                    outcome.infraError = true;
                    outcome.detail
                        = "failed to write covering-test input file: "
                          + wrote.GetError().Message();
                    return outcome;
                }
                cleanup.Activate();
                child.arguments.push_back("--input-file=" + inputFile.string());
            }

            const auto processTimeout
                = options.timeout.count() > 0
                      ? options.timeout + std::chrono::milliseconds{ 5000 }
                      : std::chrono::milliseconds{ 0 };
            const auto run
                = RunProcessWithTimeout(child, processTimeout, isInterrupted);
            if (run.interrupted)
            {
                outcome.interrupted = true;
                return outcome;
            }
            if (!run.started)
            {
                outcome.infraError = true;
                outcome.detail
                    = "failed to start test binary: " + run.startError;
                return outcome;
            }
            if (run.timedOut)
            {
                outcome.status = MutantStatus::kTimedOut;
                outcome.detail = "test execution timed out";
                return outcome;
            }
            if (run.status.Succeeded())
            {
                outcome.status = MutantStatus::kSurvived;
                outcome.detail
                    = mutant.coveringTests.empty()
                          ? "all tests passed"
                          : "all " + std::to_string(mutant.coveringTests.size())
                                + " covering test(s) passed";
                return outcome;
            }
            outcome.detail = FirstNonEmptyLine(run.combinedOutput);
            if (outcome.detail.empty())
            {
                outcome.detail = run.status.Describe();
            }
            if (run.status.Crashed()
                || run.status.code == kCatchTestFailureExitCode)
            {
                outcome.status = MutantStatus::kKilled;
                return outcome;
            }
            outcome.infraError = true;
            outcome.detail = "test runner exited with code "
                             + std::to_string(run.status.code)
                             + " (infrastructure error, not a test failure): "
                             + outcome.detail;
            return outcome;
        }

        void
        RecordMutantStatus(MutationReport &report, MutantStatus status) noexcept
        {
            switch (status)
            {
                case MutantStatus::kKilled:
                    ++report.killed;
                    break;
                case MutantStatus::kSurvived:
                    ++report.survived;
                    break;
                case MutantStatus::kTimedOut:
                    ++report.timedOut;
                    break;
                case MutantStatus::kBuildError:
                    ++report.buildErrors;
                    break;
                case MutantStatus::kPending:
                case MutantStatus::kNoCoveringTests:
                    break;
            }
        }

        bool
        EvaluateSingleMutant(const MutationOptions &options,
                             MutantCandidate &mutant,
                             const std::string &originalText,
                             const std::function<bool()> &isInterrupted,
                             MutationReport &report,
                             bool &needsCleanRebuild,
                             bool &restoreFailed)
        {
            if (isInterrupted())
            {
                report.errors.emplace_back("mutation testing interrupted");
                return false;
            }

            const auto started = std::chrono::steady_clock::now();
            const auto currentOnDisk = ReadFile(mutant.file);
            if (!currentOnDisk)
            {
                report.errors.push_back("failed to verify source file '"
                                        + PathText(mutant.file)
                                        + "' before mutation: "
                                        + currentOnDisk.GetError().Message());
                return false;
            }
            if (*currentOnDisk != originalText)
            {
                report.errors.push_back(
                    "source file '" + PathText(mutant.file)
                    + "' changed on disk before mutation; aborting to avoid "
                      "overwriting edits");
                return false;
            }

            FileRestoreGuard guard{ mutant.file, originalText };
            const std::string mutatedText
                = ApplyMutantToSource(originalText, mutant);
            if (auto wrote = WriteFileAtomically(mutant.file, mutatedText);
                !wrote)
            {
                report.errors.push_back(wrote.GetError().Message());
                return false;
            }
            guard.MarkDirty(mutatedText);

            MutantStatus status = MutantStatus::kPending;
            std::string detail;
            bool aborted = false;
            std::string abortError;
            bool buildInterrupted = false;
            needsCleanRebuild = true;
            if (!RunMutationBuild(options,
                                  isInterrupted,
                                  true,
                                  detail,
                                  buildInterrupted))
            {
                if (buildInterrupted || isInterrupted())
                {
                    aborted = true;
                    abortError = "mutation testing interrupted";
                }
                else
                {
                    status = MutantStatus::kBuildError;
                    ++report.buildErrors;
                }
            }
            else if (isInterrupted())
            {
                aborted = true;
                abortError = "mutation testing interrupted";
            }
            else
            {
                const auto testRun
                    = RunMutationTestBinary(options, mutant, isInterrupted);
                if (testRun.interrupted)
                {
                    aborted = true;
                    abortError = "mutation testing interrupted";
                }
                else if (testRun.infraError)
                {
                    aborted = true;
                    abortError = testRun.detail;
                }
                else
                {
                    status = testRun.status;
                    detail = testRun.detail;
                    RecordMutantStatus(report, status);
                }
            }

            std::string restoreError;
            if (!guard.Restore(restoreError))
            {
                restoreFailed = true;
                report.errors.push_back(restoreError);
                if (aborted && !abortError.empty())
                {
                    report.errors.push_back(abortError);
                }
                return false;
            }
            if (aborted)
            {
                report.errors.push_back(abortError);
                return false;
            }

            const auto elapsed
                = std::chrono::duration_cast<std::chrono::microseconds>(
                      std::chrono::steady_clock::now() - started)
                      .count();
            report.outcomes.push_back(
                { std::move(mutant), status, elapsed, std::move(detail) });
            return true;
        }
    } // namespace

    MutationReport
    RunMutationTesting(const MutationOptions &options)
    {
        MutationReport report;
        report.dryRun = options.dryRun;

        if (options.targets.empty())
        {
            report.errors.emplace_back(
                "--mutate needs at least one source file or directory");
            return report;
        }

        if (!options.dryRun)
        {
            if (!options.callbacks.build && options.buildCommand.empty())
            {
                report.errors.emplace_back(
                    "--mutate needs --mutate-build=COMMAND to rebuild each "
                    "mutant (or pass --mutate-dry-run)");
                return report;
            }
            if (!options.callbacks.runTests && options.testBinary.empty())
            {
                report.errors.emplace_back(
                    "mutation testing needs a test binary path");
                return report;
            }
        }

        std::vector<std::filesystem::path> files;
        CollectTargetFiles(options.targets, files, report.errors);
        if (!report.errors.empty())
        {
            return report;
        }

        std::vector<MutantCandidate> discovered;
        std::map<std::filesystem::path, std::string> originals;
        for (const auto &file : files)
        {
            auto contents = ReadFile(file);
            if (!contents)
            {
                report.errors.push_back(contents.GetError().Message());
                continue;
            }
            auto perFile = DiscoverMutantsInSource(file,
                                                   *contents,
                                                   options.coverageMap,
                                                   options.changedLines);
            originals.emplace(file, std::move(*contents));
            discovered.insert(discovered.end(),
                              std::make_move_iterator(perFile.begin()),
                              std::make_move_iterator(perFile.end()));
        }
        if (!report.errors.empty())
        {
            return report;
        }
        for (std::size_t index = 0; index < discovered.size(); ++index)
        {
            discovered[index].id = "m" + std::to_string(index + 1);
        }

        std::vector<MutantCandidate> selected
            = SelectMutantsForRun(discovered,
                                  options.coverageMap != nullptr,
                                  options.limit,
                                  report);

        if (options.dryRun)
        {
            for (auto &mutant : selected)
            {
                report.outcomes.push_back(
                    { std::move(mutant), MutantStatus::kPending, 0, {} });
            }
            return report;
        }

        if (selected.empty())
        {
            return report;
        }

        const ScopedInterruptGuard interruptGuard;
        const std::function<bool()> isInterrupted = [&]() noexcept -> bool {
            return gMutationInterrupted != 0
                   || (options.callbacks.isInterrupted
                       && options.callbacks.isInterrupted());
        };

        std::string baselineError;
        bool baselineInterrupted = false;
        if (!RunMutationBuild(options,
                              isInterrupted,
                              true,
                              baselineError,
                              baselineInterrupted))
        {
            report.errors.push_back(
                baselineInterrupted
                    ? "mutation testing interrupted during baseline build"
                    : "baseline build failed before mutation testing: "
                          + baselineError);
            return report;
        }

        MutantCandidate baseline;
        baseline.id = "baseline";
        if (options.coverageMap != nullptr)
        {
            baseline.coveringTests = CollectUniqueCoveringTests(selected);
        }
        const auto baselineRun
            = RunMutationTestBinary(options, baseline, isInterrupted);
        if (baselineRun.interrupted)
        {
            report.errors.emplace_back(
                "mutation testing interrupted during baseline test run");
            return report;
        }
        if (baselineRun.infraError
            || baselineRun.status != MutantStatus::kSurvived)
        {
            report.errors.push_back(
                "baseline tests failed before mutation testing: "
                + (baselineRun.detail.empty()
                       ? std::string{ MutantStatusName(baselineRun.status) }
                       : baselineRun.detail));
            return report;
        }

        bool needsCleanRebuild = false;
        bool restoreFailed = false;
        for (auto &mutant : selected)
        {
            if (!EvaluateSingleMutant(options,
                                      mutant,
                                      originals.at(mutant.file),
                                      isInterrupted,
                                      report,
                                      needsCleanRebuild,
                                      restoreFailed))
            {
                break;
            }
        }

        if (needsCleanRebuild && !restoreFailed)
        {
            std::string restoreBuildError;
            bool ignoredInterrupted = false;
            if (!RunMutationBuild(options,
                                  isInterrupted,
                                  false,
                                  restoreBuildError,
                                  ignoredInterrupted))
            {
                report.errors.push_back(
                    "final clean rebuild failed after restoring sources: "
                    + restoreBuildError);
            }
        }

        return report;
    }

    std::string
    FormatMutationSummary(const MutationReport &report)
    {
        std::string text;
        for (const auto &error : report.errors)
        {
            text += "ERROR: " + error + '\n';
        }
        if (report.dryRun)
        {
            std::size_t pending = 0;
            for (const auto &outcome : report.outcomes)
            {
                if (outcome.status != MutantStatus::kPending)
                {
                    continue;
                }
                ++pending;
                text += FormatMutantHeader("MUTANT", outcome.mutant);
                if (!outcome.mutant.coveringTests.empty())
                {
                    text
                        += " ["
                           + std::to_string(outcome.mutant.coveringTests.size())
                           + " covering test(s)]";
                }
                text += '\n';
            }
            text += "Mutation dry run: " + std::to_string(pending)
                    + " candidate mutant(s)";
            if (report.noCoveringTests > 0)
            {
                text += ", " + std::to_string(report.noCoveringTests)
                        + " uncovered skipped";
            }
            text += '\n';
            return text;
        }

        for (const auto &outcome : report.outcomes)
        {
            if (outcome.status != MutantStatus::kSurvived)
            {
                continue;
            }
            text += FormatMutantHeader("SURVIVED", outcome.mutant);
            if (!outcome.detail.empty())
            {
                text += " -- " + outcome.detail;
            }
            text += '\n';
        }

        char scoreBuffer[32];
        std::snprintf(scoreBuffer,
                      sizeof(scoreBuffer),
                      "%.1f%%",
                      report.MutationScore());
        text += "Mutation testing: " + std::to_string(report.killed)
                + " killed, " + std::to_string(report.survived) + " survived, "
                + std::to_string(report.timedOut) + " timed out, "
                + std::to_string(report.buildErrors) + " build error(s), "
                + std::to_string(report.noCoveringTests)
                + " uncovered (score: " + scoreBuffer + ")\n";
        return text;
    }

    std::string
    FormatMutationJson(const MutationReport &report)
    {
        JsonValue root = JsonValue::Object();
        root.Set("format", "catch3-mutation");
        root.Set("version", 1);
        root.Set("dryRun", report.dryRun);

        JsonValue summary = JsonValue::Object();
        summary.Set("killed", static_cast<std::uint64_t>(report.killed));
        summary.Set("survived", static_cast<std::uint64_t>(report.survived));
        summary.Set("timedOut", static_cast<std::uint64_t>(report.timedOut));
        summary.Set("buildErrors",
                    static_cast<std::uint64_t>(report.buildErrors));
        summary.Set("noCoveringTests",
                    static_cast<std::uint64_t>(report.noCoveringTests));
        summary.Set("viable", static_cast<std::uint64_t>(report.Viable()));
        summary.Set("score", report.MutationScore());
        root.Set("summary", std::move(summary));

        JsonValue mutants = JsonValue::Array();
        for (const auto &outcome : report.outcomes)
        {
            JsonValue item = JsonValue::Object();
            item.Set("id", outcome.mutant.id);
            item.Set("file", PathText(outcome.mutant.file));
            item.Set("line", static_cast<std::uint64_t>(outcome.mutant.line));
            item.Set("column",
                     static_cast<std::uint64_t>(outcome.mutant.column));
            item.Set("kind", MutantKindName(outcome.mutant.kind));
            item.Set("original", outcome.mutant.original);
            item.Set("replacement", outcome.mutant.replacement);
            item.Set("status", MutantStatusName(outcome.status));
            item.Set("durationMicroseconds", outcome.durationMicroseconds);
            if (!outcome.detail.empty())
            {
                item.Set("detail", outcome.detail);
            }
            JsonValue covering = JsonValue::Array();
            for (const auto &name : outcome.mutant.coveringTests)
            {
                covering.Append(name);
            }
            item.Set("coveringTests", std::move(covering));
            mutants.Append(std::move(item));
        }
        root.Set("mutants", std::move(mutants));

        JsonValue errors = JsonValue::Array();
        for (const auto &message : report.errors)
        {
            errors.Append(message);
        }
        root.Set("errors", std::move(errors));
        return root.ToPrettyString();
    }
} // namespace Canonique::Catch3::Runner
