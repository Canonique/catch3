// Copyright (c) 2026 Progmasoft.
// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// The state the scheduler keeps of jobs, workers and tests.

#include <Progmasoft/Catch3/Results.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "Process.hpp"
#include "Protocol.hpp"
#include "ResultsJson.hpp"

namespace Progmasoft::Catch3::Runner::Scheduling
{
    using Clock = std::chrono::steady_clock;

    inline constexpr std::size_t kMaximumRecordedAssertions = 200;
    inline constexpr std::size_t kMaximumProcessOutput = 64 * 1024;
    inline constexpr std::size_t kMaximumProbes = 12;
    inline constexpr std::size_t kStartupFailuresToGiveUp = 3;
    inline constexpr std::chrono::milliseconds kStartupTimeout{ 60000 };

    inline std::int64_t
    Microseconds(Clock::duration duration)
    {
        return std::chrono::duration_cast<std::chrono::microseconds>(duration)
            .count();
    }

    inline void
    AppendBounded(std::string &target, std::string_view text)
    {
        target.append(text);
        if (target.size() > kMaximumProcessOutput)
        {
            // The end of the output says most about a crash.
            target.erase(0, target.size() - kMaximumProcessOutput);
        }
    }

    inline bool
    Satisfies(Outcome outcome)
    {
        return outcome == Outcome::kPassed
               || outcome == Outcome::kFailedAsExpected
               || outcome == Outcome::kUpToDate;
    }

    inline bool
    Passing(Outcome outcome)
    {
        return outcome == Outcome::kPassed
               || outcome == Outcome::kFailedAsExpected
               || outcome == Outcome::kSkipped;
    }

    /// What a worker is asked to do: run tests in order, the last one
    /// being the one the job is about.
    struct Job final
    {
        enum class Kind : std::uint8_t
        {
            /// An attempt of a planned test.
            kAttempt,
            /// A run that tells whether a failure depends on the tests
            /// before it; its result is not an attempt.
            kProbe,
        };

        Kind kind = Kind::kAttempt;
        std::size_t test = 0;
        /// Catalog indices to run first, in the same process.
        std::vector<std::size_t> before;
        bool fresh = false;
        /// One of the processes of --bench-processes. It starts the program
        /// anew: a fork of the runner would have the runner's address layout
        /// and heap, which is what these processes are there to vary.
        bool benchmarkProcess = false;
        std::optional<std::uint32_t> seed;
        /// For a probe: the tests that ran before it.
        std::vector<std::size_t> probeSequence;
    };

    /// One test being run in a worker.
    struct Running final
    {
        std::size_t catalogIndex = 0;
        bool target = false;
        Attempt attempt;
        std::size_t historyLength = 0;
        Clock::time_point start;
        Clock::time_point deadline = Clock::time_point::max();
        bool fatal = false;
    };

    struct Worker final
    {
        std::size_t id = 0;
        std::unique_ptr<ChildProcess> process;
        std::thread outputReader;
        std::thread errorReader;
        bool ready = false;
        bool forked = false;
        bool dedicated = false;
        bool quitting = false;
        bool outputClosed = false;
        bool errorsClosed = false;
        bool timeoutProbed = false;
        bool killedForTimeout = false;
        Clock::time_point killDeadline = Clock::time_point::max();
        std::string outputBuffer;
        std::optional<std::uint32_t> seed;
        Clock::time_point started;
        std::optional<Job> job;
        /// Additional plain jobs already written to this worker's command pipe.
        std::deque<Job> pipeline;
        /// Index into `job->before`, or its size for the target.
        std::size_t step = 0;
        std::optional<Running> running;
        /// Reusable temporary directory for this worker.
        std::string tempDir;
        /// Catalog indices this process has run, in order.
        std::vector<std::size_t> history;
        std::string startupOutput;
        /// In a coverage run, where the profile of the attempt this process
        /// was started for goes, without its extension; empty for a process
        /// that runs other tests first or only probes.
        std::string coverageProfile;
    };

    struct Event final
    {
        enum class Kind : std::uint8_t
        {
            kLine,
            kErrors,
            kOutputClosed,
            kErrorsClosed,
        };
        std::size_t worker = 0;
        Kind kind = Kind::kLine;
        std::string text;
    };

    /// The search for the test that leaves state behind.
    struct Bisection final
    {
        enum class Stage : std::uint8_t
        {
            kNone,
            kConfirming,
            kSearching,
            kDone,
        };
        Stage stage = Stage::kNone;
        std::vector<std::size_t> candidates;
        std::vector<std::size_t> probing;
        std::size_t probes = 0;
        std::optional<std::size_t> culprit;
        bool reproduced = false;
    };

    struct TestState final
    {
        TestResult result;
        bool queued = false;
        bool finished = false;
        std::size_t pendingJobs = 0;
        std::size_t retriesUsed = 0;
        std::size_t repeatsLeft = 0;
        /// Whether the test runs in the processes of --bench-processes, and
        /// how many of them are still to start.
        bool benchmarking = false;
        std::size_t benchProcessesLeft = 0;
        Bisection bisection;
    };

    inline void
    AppendJsonEscaped(std::string &target, std::string_view text)
    {
        for (const char ch : text)
        {
            const auto byte = static_cast<unsigned char>(ch);
            switch (ch)
            {
                case '"':
                    target += R"(\")";
                    break;
                case '\\':
                    target += R"(\\)";
                    break;
                case '\b':
                    target += R"(\b)";
                    break;
                case '\f':
                    target += R"(\f)";
                    break;
                case '\n':
                    target += R"(\n)";
                    break;
                case '\r':
                    target += R"(\r)";
                    break;
                case '\t':
                    target += R"(\t)";
                    break;
                default:
                    if (byte < 0x20U)
                    {
                        static constexpr char kHex[] = "0123456789abcdef";
                        const auto code = static_cast<unsigned>(byte);
                        target += R"(\u00)";
                        target.push_back(kHex[(code >> 4U) & 0x0FU]);
                        target.push_back(kHex[code & 0x0FU]);
                    }
                    else
                    {
                        target.push_back(ch);
                    }
                    break;
            }
        }
    }

    inline std::string
    BuildRunCommand(std::size_t catalogIndex,
                    std::size_t attemptNumber,
                    const std::string &tempDir,
                    bool keepTemp,
                    bool recordSections)
    {
        std::string line;
        line.reserve(96 + tempDir.size());
        line += R"({"t":"run","index":)";
        line += std::to_string(catalogIndex);
        line += R"(,"attempt":)";
        line += std::to_string(attemptNumber);
        line += R"(,"temp":")";
        AppendJsonEscaped(line, tempDir);
        line.push_back('"');
        if (!keepTemp)
        {
            line += R"(,"keepTemp":false)";
        }
        if (recordSections)
        {
            line += R"(,"sections":true)";
        }
        line += "}\n";
        return line;
    }

    /// Applies one protocol message for the active `running` step. Returns
    /// true when a non-fatal `end` message completed the step.
    inline bool
    ApplyRunningMessage(Running &running,
                        const std::string &kind,
                        const JsonValue &message)
    {
        Attempt &attempt = running.attempt;
        if (kind == "section")
        {
            if (message["begin"].AsBoolean())
            {
                SectionRecord section;
                section.name = message["name"].AsString();
                section.file = message["file"].AsString();
                section.line
                    = static_cast<std::size_t>(message["line"].AsUnsigned());
                section.depth
                    = static_cast<std::size_t>(message["depth"].AsUnsigned());
                section.startMicroseconds = message["at"].AsInteger();
                section.durationMicroseconds = -1;
                if (attempt.sections.size() < 1000)
                {
                    attempt.sections.push_back(section);
                }
            }
            else if (!running.fatal)
            {
                // After a fatal signal Catch2 closes the open sections itself;
                // they stay open here, because the crash happened inside them.
                const auto depth = message["depth"].AsUnsigned();
                for (auto section = attempt.sections.rbegin();
                     section != attempt.sections.rend();
                     ++section)
                {
                    if (section->depth == depth
                        && section->durationMicroseconds < 0)
                    {
                        section->durationMicroseconds
                            = message["duration"].AsInteger();
                        break;
                    }
                }
            }
            return false;
        }
        if (kind == "at")
        {
            attempt.lastLocation = message["location"].AsString();
            return false;
        }
        if (kind == "assertion")
        {
            // Newer than any location sent before it, which is sent only now
            // and then.
            attempt.lastLocation
                = message["file"].AsString() + ":"
                  + std::to_string(message["line"].AsUnsigned());
            if (attempt.assertions.size() < kMaximumRecordedAssertions)
            {
                attempt.assertions.push_back(AssertionFromJson(message));
            }
            return false;
        }
        if (kind == "benchmark")
        {
            attempt.benchmarks.push_back(BenchmarkFromJson(message));
            return false;
        }
        if (kind == "bench-report")
        {
            attempt.benchmarkReports.push_back(message["report"].AsString());
            return false;
        }
        if (kind == "fatal")
        {
            running.fatal = true;
            attempt.fatalMessage = message["message"].AsString();
            if (!message["location"].AsString().empty())
            {
                attempt.lastLocation = message["location"].AsString();
            }
            return false;
        }
        if (kind == "end")
        {
            attempt.outcome = OutcomeFromName(message["outcome"].AsString())
                                  .value_or(Outcome::kFailed);
            attempt.category = CategoryFromName(message["category"].AsString())
                                   .value_or(FailureCategory::kNone);
            if (running.fatal)
            {
                attempt.outcome = Outcome::kCrashed;
                attempt.category = FailureCategory::kCrash;
            }
            attempt.assertionsPassed
                = static_cast<std::size_t>(message["passed"].AsUnsigned());
            attempt.assertionsFailed
                = static_cast<std::size_t>(message["failed"].AsUnsigned());
            attempt.durationMicroseconds = message["duration"].AsInteger();
            attempt.standardOutput = message["stdout"].AsString();
            attempt.standardError = message["stderr"].AsString();
            if (!message["keptTemp"].AsString().empty())
            {
                attempt.temporaryDirectory = message["keptTemp"].AsString();
            }
            // After a fatal condition the worker dies and its exit completes
            // the attempt.
            return !running.fatal;
        }
        return false;
    }
} // namespace Progmasoft::Catch3::Runner::Scheduling
