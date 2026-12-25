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
        /// original bytes on scope exit.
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
                Restore();
            }

            bool
            Restore()
            {
                if (!dirty_)
                {
                    return true;
                }
                const auto status = WriteFileAtomically(path_, original_);
                if (status)
                {
                    dirty_ = false;
                    return true;
                }
                return false;
            }

            void
            MarkDirty() noexcept
            {
                dirty_ = true;
            }

        private:
            std::filesystem::path path_;
            std::string original_;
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
            ExitStatus status;
            std::string combinedOutput;
            std::string startError;
        };

        ProcessRunResult
        RunProcessWithTimeout(const ChildOptions &options,
                              std::chrono::milliseconds timeout)
        {
            ProcessRunResult result;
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

            if (timeout.count() > 0)
            {
                if (const auto status = child.WaitFor(timeout))
                {
                    result.status = *status;
                }
                else
                {
                    result.timedOut = true;
                    child.Kill();
                    result.status = child.Wait();
                }
            }
            else
            {
                result.status = child.Wait();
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

        ChildOptions
        ShellCommandOptions(const std::string &command,
                            const std::filesystem::path &workingDirectory)
        {
            ChildOptions options;
            options.workingDirectory = workingDirectory;
            options.searchPath = true;
#if defined(_WIN32)
            options.arguments = { "cmd.exe", "/C", command };
#else
            options.arguments = { "/bin/sh", "-c", command };
#endif
            return options;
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

        const bool useDefaultBuild = !options.callbacks.build;
        const bool useDefaultRunner = !options.callbacks.runTests;
        if (!options.dryRun)
        {
            if (useDefaultBuild && options.buildCommand.empty())
            {
                report.errors.emplace_back(
                    "--mutate needs --mutate-build=COMMAND to rebuild each "
                    "mutant (or pass --mutate-dry-run)");
                return report;
            }
            if (useDefaultRunner && options.testBinary.empty())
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

        if (options.dryRun)
        {
            std::size_t listed = 0;
            for (auto &mutant : discovered)
            {
                if (options.coverageMap != nullptr
                    && mutant.coveringTests.empty())
                {
                    ++report.noCoveringTests;
                    report.outcomes.push_back(
                        { std::move(mutant),
                          MutantStatus::kNoCoveringTests,
                          0,
                          "no covering test in coverage map" });
                    continue;
                }
                if (options.limit > 0 && listed >= options.limit)
                {
                    break;
                }
                ++listed;
                report.outcomes.push_back(
                    { std::move(mutant), MutantStatus::kPending, 0, {} });
            }
            return report;
        }

        const auto runBuild = [&](std::string &errorOut) -> bool {
            if (!useDefaultBuild)
            {
                return options.callbacks.build(errorOut);
            }
            const auto run = RunProcessWithTimeout(
                ShellCommandOptions(options.buildCommand,
                                    options.workingDirectory),
                std::chrono::milliseconds{ 0 });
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
        };

        {
            std::string baselineError;
            if (!runBuild(baselineError))
            {
                report.errors.push_back(
                    "baseline build failed before mutation testing: "
                    + baselineError);
                return report;
            }
        }

        const auto runTestsForMutant
            = [&](const MutantCandidate &mutant,
                  std::string &detail) -> MutantStatus {
            if (!useDefaultRunner)
            {
                return options.callbacks.runTests(mutant, detail);
            }
            std::error_code tempError;
            const auto tempDir
                = std::filesystem::temp_directory_path(tempError);
            const auto inputFile
                = tempDir / ("catch3-mutant-" + UniqueName() + ".input");
            struct CleanupFile final
            {
                std::filesystem::path path;
                bool active = false;
                ~CleanupFile()
                {
                    if (active)
                    {
                        std::error_code ec;
                        std::filesystem::remove(path, ec);
                    }
                }
            } cleanup{ inputFile, false };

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
                    detail = wrote.GetError().Message();
                    return MutantStatus::kBuildError;
                }
                cleanup.active = true;
                child.arguments.push_back("--input-file=" + inputFile.string());
            }

            const auto processTimeout
                = options.timeout.count() > 0
                      ? options.timeout + std::chrono::milliseconds{ 5000 }
                      : std::chrono::milliseconds{ 0 };
            const auto run = RunProcessWithTimeout(child, processTimeout);
            if (!run.started)
            {
                detail = run.startError;
                return MutantStatus::kBuildError;
            }
            if (run.timedOut)
            {
                detail = "test execution timed out";
                return MutantStatus::kTimedOut;
            }
            if (run.status.Succeeded())
            {
                detail = mutant.coveringTests.empty()
                             ? "all tests passed"
                             : "all "
                                   + std::to_string(mutant.coveringTests.size())
                                   + " covering test(s) passed";
                return MutantStatus::kSurvived;
            }
            detail = FirstNonEmptyLine(run.combinedOutput);
            if (detail.empty())
            {
                detail = run.status.Describe();
            }
            return MutantStatus::kKilled;
        };

        std::size_t evaluated = 0;
        for (auto &mutant : discovered)
        {
            if (options.coverageMap != nullptr && mutant.coveringTests.empty())
            {
                ++report.noCoveringTests;
                report.outcomes.push_back(
                    { std::move(mutant),
                      MutantStatus::kNoCoveringTests,
                      0,
                      "no covering test in coverage map" });
                continue;
            }
            if (options.limit > 0 && evaluated >= options.limit)
            {
                break;
            }
            ++evaluated;

            const auto started = std::chrono::steady_clock::now();
            const std::string &originalText = originals.at(mutant.file);
            FileRestoreGuard guard{ mutant.file, originalText };

            const std::string mutatedText
                = ApplyMutantToSource(originalText, mutant);
            if (auto wrote = WriteFileAtomically(mutant.file, mutatedText);
                !wrote)
            {
                report.errors.push_back(wrote.GetError().Message());
                break;
            }
            guard.MarkDirty();

            MutantStatus status = MutantStatus::kPending;
            std::string detail;
            if (!runBuild(detail))
            {
                status = MutantStatus::kBuildError;
                ++report.buildErrors;
            }
            else
            {
                status = runTestsForMutant(mutant, detail);
                if (status == MutantStatus::kKilled)
                {
                    ++report.killed;
                }
                else if (status == MutantStatus::kSurvived)
                {
                    ++report.survived;
                }
                else if (status == MutantStatus::kTimedOut)
                {
                    ++report.timedOut;
                }
                else if (status == MutantStatus::kBuildError)
                {
                    ++report.buildErrors;
                }
            }

            if (!guard.Restore())
            {
                report.errors.push_back("failed to restore original file '"
                                        + PathText(mutant.file) + "'");
                break;
            }

            const auto elapsed
                = std::chrono::duration_cast<std::chrono::microseconds>(
                      std::chrono::steady_clock::now() - started)
                      .count();
            report.outcomes.push_back(
                { std::move(mutant), status, elapsed, std::move(detail) });
        }

        if (evaluated > 0 && report.errors.empty())
        {
            std::string restoreBuildError;
            (void)runBuild(restoreBuildError);
        }

        return report;
    }

    std::string
    FormatMutationSummary(const MutationReport &report)
    {
        std::string text;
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
                text += "MUTANT [" + outcome.mutant.id + "] "
                        + PathText(outcome.mutant.file) + ':'
                        + std::to_string(outcome.mutant.line) + ':'
                        + std::to_string(outcome.mutant.column) + " ("
                        + std::string{ MutantKindName(outcome.mutant.kind) }
                        + "): '" + outcome.mutant.original + "' -> '"
                        + outcome.mutant.replacement + '\'';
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
            text += "SURVIVED [" + outcome.mutant.id + "] "
                    + PathText(outcome.mutant.file) + ':'
                    + std::to_string(outcome.mutant.line) + ':'
                    + std::to_string(outcome.mutant.column) + " ("
                    + std::string{ MutantKindName(outcome.mutant.kind) }
                    + "): '" + outcome.mutant.original + "' -> '"
                    + outcome.mutant.replacement + '\'';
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
