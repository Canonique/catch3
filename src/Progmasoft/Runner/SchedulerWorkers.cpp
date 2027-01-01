// Copyright (c) 2026 Progmasoft.
// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <thread>
#include <utility>

#if !defined(_WIN32)
#    include <cerrno>
#    include <poll.h>
#    include <unistd.h>
#endif

#include "Execution.hpp"
#include "Files.hpp"
#include "Process.hpp"
#include "ResultsJson.hpp"
#include "SchedulerClass.hpp"
#include "TemporaryDirectory.hpp"

namespace Progmasoft::Catch3::Runner::Scheduling
{
    using std::chrono::milliseconds;

    namespace
    {
        bool
        ConsumeLiteral(std::string_view &input,
                       std::string_view prefix) noexcept
        {
            if (input.size() < prefix.size()
                || input.substr(0, prefix.size()) != prefix)
            {
                return false;
            }
            input.remove_prefix(prefix.size());
            return true;
        }

        template<typename Int>
        bool
        ConsumeInt(std::string_view &input, Int &out) noexcept
        {
            const char *begin = input.data();
            const char *end = begin + input.size();
            const auto [ptr, ec] = std::from_chars(begin, end, out);
            if (ec != std::errc{} || ptr == begin)
            {
                return false;
            }
            input.remove_prefix(static_cast<std::size_t>(ptr - begin));
            return true;
        }

        bool
        ParseFastPassedEnd(std::string_view line,
                           std::size_t &passed,
                           std::size_t &failed,
                           std::int64_t &duration) noexcept
        {
            std::size_t index = 0;
            std::size_t attempt = 0;
            if (!ConsumeLiteral(line, R"({"t":"end","index":)")
                || !ConsumeInt(line, index)
                || !ConsumeLiteral(line, R"(,"attempt":)")
                || !ConsumeInt(line, attempt)
                || !ConsumeLiteral(line, R"(,"outcome":"passed","passed":)")
                || !ConsumeInt(line, passed)
                || !ConsumeLiteral(line, R"(,"failed":)")
                || !ConsumeInt(line, failed)
                || !ConsumeLiteral(line, R"(,"duration":)")
                || !ConsumeInt(line, duration) || line != "}")
            {
                return false;
            }
            return true;
        }
    } // namespace

    void
    Scheduler::HandleLine(Worker &worker, std::string_view line)
    {
        std::size_t fastPassed = 0;
        std::size_t fastFailed = 0;
        std::int64_t fastDuration = 0;
        if (ParseFastPassedEnd(line, fastPassed, fastFailed, fastDuration))
        {
            if (!worker.running || worker.timeoutProbed)
            {
                return;
            }
            Attempt &attempt = worker.running->attempt;
            attempt.outcome
                = worker.running->fatal ? Outcome::kCrashed : Outcome::kPassed;
            attempt.category = worker.running->fatal ? FailureCategory::kCrash
                                                     : FailureCategory::kNone;
            attempt.assertionsPassed = fastPassed;
            attempt.assertionsFailed = fastFailed;
            attempt.durationMicroseconds = fastDuration;
            if (!worker.running->fatal)
            {
                StepEnded(worker);
            }
            return;
        }
        auto parsed = ParseJson(line);
        if (!parsed)
        {
            // Not a message: something wrote to the protocol stream.
            if (worker.running)
            {
                std::string output;
                output.reserve(line.size() + 1);
                output.append(line);
                output.push_back('\n');
                AppendBounded(worker.running->attempt.processOutput, output);
            }
            return;
        }
        HandleMessage(worker, *parsed);
    }

    void
    Scheduler::HandleMessage(Worker &worker, const JsonValue &message)
    {
        const std::string &kind = message["t"].AsString();
        if (kind == "hello")
        {
            const std::string &identity = message["identity"].AsString();
            if (!(worker.forked && identity == "forked")
                && identity != catalog_.Identity())
            {
                notes_.push_back(
                    "a worker saw different tests than the runner; "
                    "the binary may have changed during the run");
                KillWorker(worker);
                return;
            }
            worker.ready = true;
            startupFailures_ = 0;
            // What the listeners printed when the worker started.
            const std::string &output = message["output"].AsString();
            if (!output.empty())
            {
                AppendBounded(worker.startupOutput, output);
                std::fwrite(output.data(), 1, output.size(), stderr);
                std::fflush(stderr);
            }
            return;
        }
        if (!worker.running)
        {
            return;
        }
        if (worker.timeoutProbed && kind == "end")
        {
            // Deadline already expired; keep the attempt timed out
            // while collecting any final diagnostics before SIGKILL.
            return;
        }
        if (ApplyRunningMessage(*worker.running, kind, message))
        {
            StepEnded(worker);
        }
    }

    /// The current step of a worker's job ended normally.
    void
    Scheduler::StepEnded(Worker &worker)
    {
        Running running = std::move(*worker.running);
        worker.running.reset();
        worker.timeoutProbed = false;
        worker.killDeadline = Clock::time_point::max();
        worker.history.push_back(running.catalogIndex);
        if (!running.target)
        {
            // A test run only to set up a probe or a replay. If it
            // could not run, the job cannot either.
            ++worker.step;
            StartStep(worker);
            return;
        }
        Complete(worker, std::move(running.attempt), running.historyLength);
        if (worker.dedicated)
        {
            Quit(worker);
            return;
        }
        if (!worker.pipeline.empty())
        {
            Job next = std::move(worker.pipeline.front());
            worker.pipeline.pop_front();
            Assign(worker, std::move(next), false);
        }
    }

    void
    Scheduler::Quit(Worker &worker) const
    {
        if (worker.quitting || options_.inProcess)
        {
            return;
        }
        worker.quitting = true;
        static_cast<void>(
            worker.process->Input().Write(Message("quit").ToString() + "\n"));
        worker.process->Input().Close();
    }

    void
    Scheduler::KillWorker(Worker &worker)
    {
        worker.quitting = true;
        if (worker.process)
        {
            worker.process->Kill();
        }
    }

    /// A worker's output closed: it ended, on purpose or not.
    void
    Scheduler::WorkerEnded(Worker &worker)
    {
        auto status = worker.process->WaitFor(milliseconds{ 5000 });
        if (!status)
        {
            worker.process->Kill();
            status = worker.process->Wait();
        }
        // A worker that never said hello failed to start, unless the
        // run was already ending.
        if (!worker.ready && !stopping_ && !infrastructureFailed_)
        {
            ++startupFailures_;
            lastStartupOutput_ = worker.startupOutput;
            if (startupFailures_ >= kStartupFailuresToGiveUp)
            {
                infrastructureFailed_ = true;
                std::string note
                    = "workers could not start (" + status->Describe() + ")";
                if (!lastStartupOutput_.empty())
                {
                    note += ": " + lastStartupOutput_;
                }
                notes_.push_back(note);
            }
        }
        bool keepWorkerTemp = false;
        if (worker.running)
        {
            Running running = std::move(*worker.running);
            worker.running.reset();
            Attempt &attempt = running.attempt;
            if (worker.killedForTimeout)
            {
                attempt.outcome = Outcome::kTimedOut;
                attempt.category = FailureCategory::kTimeout;
            }
            else
            {
                attempt.outcome = Outcome::kCrashed;
                attempt.category = FailureCategory::kCrash;
                attempt.exitDescription = status->Describe();
                attempt.durationMicroseconds
                    = Microseconds(Clock::now() - running.start);
            }
            if (running.target)
            {
                if (!worker.tempDir.empty()
                    && !IsDirectoryEmpty(worker.tempDir))
                {
                    attempt.temporaryDirectory = worker.tempDir;
                    keepWorkerTemp = true;
                }
                Complete(worker, std::move(attempt), running.historyLength);
            }
            else if (worker.job)
            {
                // A test before the target died: the job has to start
                // over in another process.
                Job job = std::move(*worker.job);
                ReleaseJob(worker);
                --states_[job.test].pendingJobs;
                if (job.kind == Job::Kind::kProbe)
                {
                    ProbeEnded(job, false);
                }
                else
                {
                    Enqueue(std::move(job));
                }
            }
        }
        else if (worker.job)
        {
            Job job = std::move(*worker.job);
            ReleaseJob(worker);
            --states_[job.test].pendingJobs;
            if (!infrastructureFailed_)
            {
                Enqueue(std::move(job));
            }
        }
        while (!worker.pipeline.empty())
        {
            Job pending = std::move(worker.pipeline.front());
            worker.pipeline.pop_front();
            --states_[pending.test].pendingJobs;
            if (!infrastructureFailed_ && !stopping_)
            {
                Enqueue(std::move(pending));
            }
        }
        if (!keepWorkerTemp && !worker.tempDir.empty())
        {
#if !defined(_WIN32)
            if (::rmdir(worker.tempDir.c_str()) != 0)
            {
                std::error_code error;
                std::filesystem::remove_all(worker.tempDir, error);
            }
#else
            std::error_code error;
            std::filesystem::remove_all(worker.tempDir, error);
#endif
        }
    }

    // Worker processes.
    /// Where the coverage profile of the next attempt of `job` goes,
    /// without its extension. Only an attempt that runs alone in its
    /// process gets one: a job that runs other tests first would
    /// count their lines as its own.
    std::string
    Scheduler::CoverageProfileFor(const Job &job) const
    {
        if (options_.coverageDirectory.empty()
            || job.kind != Job::Kind::kAttempt || !job.before.empty())
        {
            return {};
        }
        const std::size_t catalogIndex = plan_.tests[job.test].entry->index;
        const std::size_t attempt
            = states_[job.test].result.attempts.size() + 1;
        return (std::filesystem::path{ options_.coverageDirectory } / "profiles"
                / ("t" + std::to_string(catalogIndex) + "-a"
                   + std::to_string(attempt)))
            .string();
    }

    Worker *
    Scheduler::SpawnWorker(bool dedicated,
                           std::optional<std::uint32_t> seed,
                           std::string coverageProfile,
                           bool startProgram)
    {
        if (infrastructureFailed_)
        {
            return nullptr;
        }
        Options workerOptions = options_;
        if (seed)
        {
            workerOptions.seed = *seed;
        }
        ChildOptions child;
        child.arguments.push_back(program_);
        for (auto &argument : WorkerArguments(workerOptions))
        {
            child.arguments.push_back(std::move(argument));
        }
        const std::size_t id = ++workersStarted_;
        child.environment.emplace_back("CATCH3_WORKER", std::to_string(id));
        if (!options_.propertyDatabase.empty())
        {
            child.environment.emplace_back("CATCH3_PROPERTY_DATABASE",
                                           options_.propertyDatabase);
        }
        if (!options_.coverageDirectory.empty())
        {
            // Each runtime reads its own variable: LLVM's profile
            // runtime the file it writes at exit, gcov the directory
            // its .gcda files go below. A process that is not one
            // attempt alone writes beside the profiles, never into
            // one of them.
            const std::string base
                = !coverageProfile.empty()
                      ? coverageProfile
                      : (std::filesystem::path{ options_.coverageDirectory }
                         / "profiles" / ("other-w" + std::to_string(id)))
                            .string();
            child.environment.emplace_back("LLVM_PROFILE_FILE",
                                           base + ".profraw");
            child.environment.emplace_back("GCOV_PREFIX", base + ".gcov");
        }
        child.keptEnvironment = options_.passedEnvironment;
        bool forked = false;
        Expected<std::unique_ptr<ChildProcess>> process
            = Error{ "uninitialized" };
#if !defined(_WIN32)
        if (!startProgram && canForkWorkers_ && IsSingleThreadedProcess())
        {
            std::vector<int> closeFds;
            closeFds.reserve(workers_.size() * 3);
            for (const auto &existing : workers_)
            {
                if (!existing->process)
                {
                    continue;
                }
                if (existing->process->Input().IsOpen())
                {
                    closeFds.push_back(static_cast<int>(
                        existing->process->Input().NativeHandle()));
                }
                if (existing->process->Output().IsOpen())
                {
                    closeFds.push_back(static_cast<int>(
                        existing->process->Output().NativeHandle()));
                }
                if (existing->process->Errors().IsOpen())
                {
                    closeFds.push_back(static_cast<int>(
                        existing->process->Errors().NativeHandle()));
                }
            }
            process = ChildProcess::Fork(child, closeFds, [&] {
                return RunForkedWorker(workerOptions, catalog_, programName_);
            });
            forked = static_cast<bool>(process);
        }
        else
        {
            process = ChildProcess::Start(child);
        }
#else
        process = ChildProcess::Start(child);
#endif
        if (!process)
        {
            ++startupFailures_;
            notes_.push_back(process.GetError().Message());
            if (startupFailures_ >= kStartupFailuresToGiveUp)
            {
                infrastructureFailed_ = true;
            }
            return nullptr;
        }
        auto worker = std::make_unique<Worker>();
        worker->id = id;
        worker->forked = forked;
        worker->dedicated = dedicated;
        worker->seed = seed;
        worker->coverageProfile = std::move(coverageProfile);
        worker->tempDir
            = (temporaryRoot_ / ("w" + std::to_string(id))).string();
        worker->started = Clock::now();
        worker->process = std::move(*process);
        Worker *raw = worker.get();
#if defined(_WIN32)
        worker->outputReader = std::thread([this, raw] {
            LineReader reader{ raw->process->Output() };
            while (auto line = reader.Next())
            {
                Push({ raw->id, Event::Kind::kLine, std::move(*line) });
            }
            Push({ raw->id, Event::Kind::kOutputClosed, {} });
        });
        worker->errorReader = std::thread([this, raw] {
            char buffer[4096];
            while (true)
            {
                const auto count
                    = raw->process->Errors().Read(buffer, sizeof(buffer));
                if (count <= 0)
                {
                    break;
                }
                Push({ raw->id,
                       Event::Kind::kErrors,
                       std::string(buffer, static_cast<std::size_t>(count)) });
            }
            Push({ raw->id, Event::Kind::kErrorsClosed, {} });
        });
#endif
        workers_.push_back(std::move(worker));
        return raw;
    }

#if defined(_WIN32)
    void
    Scheduler::Push(Event event)
    {
        {
            const std::scoped_lock lock{ eventMutex_ };
            eventQueue_.push_back(std::move(event));
        }
        eventReady_.notify_one();
    }
#endif

    Worker *
    Scheduler::FindWorker(std::size_t id)
    {
        for (auto &worker : workers_)
        {
            if (worker->id == id)
            {
                return worker.get();
            }
        }
        return nullptr;
    }

    void
    Scheduler::HandleErrors(Worker &worker, std::string_view text)
    {
        if (worker.running)
        {
            AppendBounded(worker.running->attempt.processOutput, text);
        }
        else
        {
            // Output of no test: listeners and global set-up of the
            // worker. It is passed on, not lost.
            AppendBounded(worker.startupOutput, text);
            std::fwrite(text.data(), 1, text.size(), stderr);
            std::fflush(stderr);
        }
    }

#if !defined(_WIN32)
    void
    Scheduler::PollWorkers()
    {
        std::vector<struct pollfd> fds;
        std::vector<std::pair<std::size_t, bool>> targets;
        fds.reserve(workers_.size() * 2);
        targets.reserve(workers_.size() * 2);
        for (const auto &worker : workers_)
        {
            if (!worker->process)
            {
                continue;
            }
            if (!worker->outputClosed && worker->process->Output().IsOpen())
            {
                fds.push_back({ static_cast<int>(
                                    worker->process->Output().NativeHandle()),
                                POLLIN,
                                0 });
                targets.emplace_back(worker->id, true);
            }
            if (!worker->errorsClosed && worker->process->Errors().IsOpen())
            {
                fds.push_back({ static_cast<int>(
                                    worker->process->Errors().NativeHandle()),
                                POLLIN,
                                0 });
                targets.emplace_back(worker->id, false);
            }
        }
        if (fds.empty())
        {
            return;
        }
        const auto now = Clock::now();
        const auto deadline = NextDeadline();
        const int timeoutMs
            = deadline > now
                  ? static_cast<int>(
                        std::chrono::duration_cast<milliseconds>(deadline - now)
                            .count())
                  : 0;
        const int ready = ::poll(fds.data(), fds.size(), timeoutMs);
        if (ready <= 0)
        {
            return;
        }
        char buffer[16384];
        // Drain stderr before stdout so output written immediately
        // before an `end` message stays attributed to that test.
        for (const bool readOutput : { false, true })
        {
            for (std::size_t i = 0; i < fds.size(); ++i)
            {
                const auto readyMask = static_cast<unsigned>(POLLIN)
                                       | static_cast<unsigned>(POLLHUP)
                                       | static_cast<unsigned>(POLLERR);
                if (targets[i].second != readOutput
                    || (static_cast<unsigned>(fds[i].revents) & readyMask)
                           == 0U)
                {
                    continue;
                }
                Worker *worker = FindWorker(targets[i].first);
                if (worker == nullptr || !worker->process)
                {
                    continue;
                }
                if (readOutput)
                {
                    const auto count
                        = worker->process->Output().Read(buffer,
                                                         sizeof(buffer));
                    if (count <= 0)
                    {
                        if (!worker->outputBuffer.empty())
                        {
                            if (worker->outputBuffer.back() == '\r')
                            {
                                worker->outputBuffer.pop_back();
                            }
                            std::string trailing
                                = std::move(worker->outputBuffer);
                            worker->outputBuffer.clear();
                            HandleLine(*worker, trailing);
                        }
                        worker->process->Output().Close();
                        worker->outputClosed = true;
                        continue;
                    }
                    worker->outputBuffer.append(
                        buffer,
                        static_cast<std::size_t>(count));
                    std::size_t start = 0;
                    while (true)
                    {
                        const auto nl = worker->outputBuffer.find('\n', start);
                        if (nl == std::string::npos)
                        {
                            break;
                        }
                        std::size_t end = nl;
                        if (end > start
                            && worker->outputBuffer[end - 1] == '\r')
                        {
                            --end;
                        }
                        HandleLine(*worker,
                                   std::string_view{ worker->outputBuffer.data()
                                                         + start,
                                                     end - start });
                        start = nl + 1;
                    }
                    if (start > 0)
                    {
                        worker->outputBuffer.erase(0, start);
                    }
                }
                else
                {
                    const auto count
                        = worker->process->Errors().Read(buffer,
                                                         sizeof(buffer));
                    if (count <= 0)
                    {
                        worker->process->Errors().Close();
                        worker->errorsClosed = true;
                        continue;
                    }
                    HandleErrors(
                        *worker,
                        std::string_view(buffer,
                                         static_cast<std::size_t>(count)));
                }
            }
        }
    }
#endif

#if defined(_WIN32)
    void
    Scheduler::Handle(Event &event)
    {
        Worker *worker = FindWorker(event.worker);
        if (worker == nullptr)
        {
            return;
        }
        switch (event.kind)
        {
            case Event::Kind::kLine:
                HandleLine(*worker, event.text);
                break;
            case Event::Kind::kErrors:
                HandleErrors(*worker, event.text);
                break;
            case Event::Kind::kOutputClosed:
                worker->outputClosed = true;
                break;
            case Event::Kind::kErrorsClosed:
                worker->errorsClosed = true;
                break;
        }
    }
#endif

    /// Collects workers whose streams have both closed.
    void
    Scheduler::Reap()
    {
        for (auto worker = workers_.begin(); worker != workers_.end();)
        {
            if (!(*worker)->outputClosed || !(*worker)->errorsClosed)
            {
                ++worker;
                continue;
            }
#if defined(_WIN32)
            (*worker)->outputReader.join();
            (*worker)->errorReader.join();
#endif
            WorkerEnded(**worker);
            worker = workers_.erase(worker);
        }
    }
} // namespace Progmasoft::Catch3::Runner::Scheduling
