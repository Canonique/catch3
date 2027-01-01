// Copyright (c) 2026 Progmasoft.
// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <algorithm>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

#if !defined(_WIN32)
#    include <cerrno>
#    include <csignal>
#    include <poll.h>
#    include <unistd.h>
#endif

#include "Execution.hpp"
#include "Files.hpp"
#include "Process.hpp"
#include "Protocol.hpp"
#include "ResultsJson.hpp"
#include "Scheduler.hpp"
#include "SchedulerModel.hpp"
#include "TemporaryDirectory.hpp"

namespace Progmasoft::Catch3::Runner
{
    namespace
    {
        using Scheduling::AppendBounded;
        using Scheduling::ApplyRunningMessage;
        using Scheduling::Bisection;
        using Scheduling::BuildRunCommand;
        using Scheduling::Clock;
        using Scheduling::Event;
        using Scheduling::Job;
        using Scheduling::kMaximumProbes;
        using Scheduling::kMaximumProcessOutput;
        using Scheduling::kMaximumRecordedAssertions;
        using Scheduling::kStartupFailuresToGiveUp;
        using Scheduling::kStartupTimeout;
        using Scheduling::Microseconds;
        using Scheduling::Passing;
        using Scheduling::Running;
        using Scheduling::Satisfies;
        using Scheduling::TestState;
        using Scheduling::Worker;
        using std::chrono::milliseconds;

        class Scheduler final
        {
        public:
            Scheduler(const Options &options,
                      const Plan &plan,
                      const Catalog &catalog,
                      std::string program,
                      std::string programName,
                      const SchedulerEvents &events)
                : options_{ options }
                , plan_{ plan }
                , catalog_{ catalog }
                , program_{ std::move(program) }
                , programName_{ std::move(programName) }
                , events_{ events }
                , runStart_{ Clock::now() }
            {
                std::error_code error;
                // It needs the error code declared first.
                // cppcheck-suppress useInitializationList
                temporaryRoot_ = std::filesystem::temp_directory_path(error)
                                 / ("catch3-" + UniqueName());
                const unsigned hardware = HardwareThreads();
                maximumWorkers_ = options.jobs == 0 ? hardware : options.jobs;
                maximumWorkers_ = std::max<std::size_t>(
                    1,
                    std::min(maximumWorkers_, plan.tests.size()));
                retryBudget_ = std::max<std::size_t>(5, plan.tests.size() / 10);
                canForkWorkers_ = options.coverageDirectory.empty()
                                  && IsSingleThreadedProcess();
                states_.resize(plan.tests.size());
                for (std::size_t position = 0; position < plan.tests.size();
                     ++position)
                {
                    const PlannedTest &planned = plan.tests[position];
                    const TestEntry &entry = *planned.entry;
                    TestResult &result = states_[position].result;
                    result.id = entry.key;
                    result.name = entry.name;
                    result.className = entry.className;
                    result.file = entry.file;
                    result.line = entry.line;
                    result.tags = entry.tags;
                    result.selectionReason = planned.selectionReason;
                    result.quarantined = planned.quarantined;
                    result.predictedDurationMicroseconds
                        = planned.predictedMicroseconds;
                    result.predictedFailureProbability
                        = planned.failureProbability;
                    if (planned.quarantined)
                    {
                        result.analysis.push_back("in quarantine: "
                                                  + planned.quarantineReason);
                    }
                    if (!planned.dependencies.empty())
                    {
                        hasDependencies_ = true;
                    }
                    states_[position].repeatsLeft
                        = options.repeat > 0 ? options.repeat - 1 : 0;
                }
            }

            ScheduleOutcome
            Run()
            {
                for (std::size_t position = 0; position < plan_.tests.size();
                     ++position)
                {
                    Job job;
                    job.test = position;
                    const PlannedTest &planned = plan_.tests[position];
                    if (planned.replaySequence)
                    {
                        job.before = *planned.replaySequence;
                        job.fresh = true;
                        job.seed = planned.replaySeed;
                    }
                    else if (options_.bench.processes > 1U
                             && planned.entry->benchmark)
                    {
                        states_[position].benchmarking = true;
                        states_[position].benchProcessesLeft
                            = options_.bench.processes - 1U;
                        job.fresh = true;
                        job.benchmarkProcess = true;
                    }
                    Enqueue(std::move(job));
                }
                if (options_.inProcess)
                {
                    RunInProcess();
                }
                else
                {
                    RunInWorkers();
                }
                ScheduleOutcome outcome;
                outcome.tests.reserve(states_.size());
                for (auto &state : states_)
                {
                    if (!state.finished)
                    {
                        state.result.outcome = Outcome::kNotRun;
                        if (infrastructureFailed_)
                        {
                            state.result.category
                                = FailureCategory::kInfrastructure;
                        }
                    }
                    outcome.tests.push_back(std::move(state.result));
                }
                outcome.workers = workersStarted_;
                outcome.notes = std::move(notes_);
                outcome.infrastructureFailed = infrastructureFailed_;
                std::error_code error;
                // Only an empty root goes; kept directories hold failures.
                std::filesystem::remove(temporaryRoot_, error);
                return outcome;
            }

        private:
            // Queue and dispatch.

            void
            Enqueue(Job job)
            {
                ++states_[job.test].pendingJobs;
                states_[job.test].queued = true;
                if (job.kind == Job::Kind::kProbe || !job.before.empty()
                    || states_[job.test].result.attempts.size() > 0)
                {
                    // Retries and probes go ahead of first attempts: they
                    // finish a verdict that is already overdue.
                    queue_.push_front(std::move(job));
                }
                else
                {
                    queue_.push_back(std::move(job));
                }
            }

            /// Whether the dependencies of a test have their verdicts:
            /// returns false while one is still open.
            bool
            DependenciesSettled(std::size_t position) const
            {
                for (const std::size_t dependency :
                     plan_.tests[position].dependencies)
                {
                    if (!states_[dependency].finished)
                    {
                        return false;
                    }
                }
                return true;
            }

            bool
            ResourcesFree(std::size_t position) const
            {
                for (const auto &resource :
                     plan_.tests[position].entry->resources)
                {
                    if (heldResources_.count(resource) > 0)
                    {
                        return false;
                    }
                }
                return true;
            }

            std::size_t
            RunningCount() const
            {
                std::size_t count = 0;
                for (const auto &worker : workers_)
                {
                    count += worker->job.has_value() ? 1 : 0;
                }
                return count;
            }

            /// The next job that may start now, removed from the queue.
            std::optional<Job>
            TakeRunnable()
            {
                for (auto job = queue_.begin(); job != queue_.end(); ++job)
                {
                    const std::size_t position = job->test;
                    if (job->kind == Job::Kind::kAttempt
                        && !DependenciesSettled(position))
                    {
                        continue;
                    }
                    const bool serial = plan_.tests[position].entry->serial;
                    if (serial && RunningCount() > 0)
                    {
                        // Nothing else starts until the serial test has run.
                        return std::nullopt;
                    }
                    if (serialRunning_)
                    {
                        return std::nullopt;
                    }
                    if (!ResourcesFree(position))
                    {
                        continue;
                    }
                    Job taken = std::move(*job);
                    queue_.erase(job);
                    return taken;
                }
                return std::nullopt;
            }

            /// Settles tests whose dependencies failed, and those left when
            /// the run stops early.
            void
            SettleBlocked()
            {
                if (!hasDependencies_ || !dependencyStateChanged_)
                {
                    return;
                }
                dependencyStateChanged_ = false;
                bool changed = true;
                while (changed)
                {
                    changed = false;
                    for (auto job = queue_.begin(); job != queue_.end();)
                    {
                        const std::size_t position = job->test;
                        std::string reason;
                        if (job->kind == Job::Kind::kAttempt)
                        {
                            for (const std::size_t dependency :
                                 plan_.tests[position].dependencies)
                            {
                                const auto &state = states_[dependency];
                                if (state.finished
                                    && !Satisfies(state.result.outcome))
                                {
                                    reason
                                        = "depends on '" + state.result.name
                                          + "', which "
                                          + (state.result.outcome
                                                     == Outcome::kBlocked
                                                 ? std::string{ "was blocked" }
                                                 : std::string{ OutcomeName(
                                                       state.result.outcome) });
                                    break;
                                }
                            }
                        }
                        if (reason.empty())
                        {
                            ++job;
                            continue;
                        }
                        auto &state = states_[position];
                        job = queue_.erase(job);
                        --state.pendingJobs;
                        if (state.pendingJobs == 0 && !state.finished
                            && state.result.attempts.empty())
                        {
                            state.result.outcome = Outcome::kBlocked;
                            state.result.category
                                = FailureCategory::kDependency;
                            state.result.analysis.insert(
                                state.result.analysis.begin(),
                                reason);
                            Finish(position);
                            changed = true;
                        }
                    }
                }
            }

            void
            PopulatePrecededBy(const Worker &worker,
                               std::size_t historyLength,
                               Attempt &attempt) const
            {
                attempt.precededBy.reserve(historyLength);
                for (std::size_t index = 0; index < historyLength; ++index)
                {
                    attempt.precededBy.push_back(
                        catalog_.Tests()[worker.history[index]].key);
                }
            }

            bool
            CanPipeline(const Job &job) const
            {
                if (options_.inProcess || options_.isolate
                    || !options_.coverageDirectory.empty()
                    || options_.failFast > 0 || job.kind != Job::Kind::kAttempt
                    || job.fresh || !job.before.empty() || job.seed.has_value())
                {
                    return false;
                }
                const PlannedTest &planned = plan_.tests[job.test];
                return planned.entry->resources.empty()
                       && !planned.entry->serial && !planned.entry->isolated
                       && planned.dependencies.empty();
            }

            /// Starts the next step of a worker's job.
            void
            StartStep(Worker &worker, bool sendCommand = true)
            {
                const Job &job = *worker.job;
                const bool target = worker.step >= job.before.size();
                const std::size_t catalogIndex
                    = target ? plan_.tests[job.test].entry->index
                             : job.before[worker.step];
                Running running;
                running.catalogIndex = catalogIndex;
                running.target = target;
                running.historyLength = worker.history.size();
                running.start = Clock::now();
                Attempt &attempt = running.attempt;
                attempt.worker = worker.id;
                attempt.freshProcess = worker.history.empty();
                attempt.benchmarkProcess
                    = job.benchmarkProcess && target;
                attempt.seed = worker.seed.value_or(options_.seed);
                attempt.startMicroseconds
                    = Microseconds(running.start - runStart_);
                if (target)
                {
                    const PlannedTest &planned = plan_.tests[job.test];
                    attempt.number
                        = job.kind == Job::Kind::kAttempt
                              ? states_[job.test].result.attempts.size() + 1
                              : 0;
                    if (planned.timeout.count() > 0 && !options_.inProcess)
                    {
                        running.deadline = running.start + planned.timeout;
                    }
                    attempt.coverageProfile = worker.coverageProfile;
                }
                worker.running = std::move(running);
                if (options_.inProcess || !sendCommand)
                {
                    return;
                }
                const bool recordSections
                    = !options_.jsonPath.empty() || !options_.tracePath.empty();
                if (!worker.process->Input().Write(
                        BuildRunCommand(catalogIndex,
                                        worker.running->attempt.number,
                                        worker.tempDir,
                                        target,
                                        recordSections)))
                {
                    // The worker died; its closed output reports it.
                }
            }

            void
            SendPipelinedBatch(Worker &worker)
            {
                const bool recordSections
                    = !options_.jsonPath.empty() || !options_.tracePath.empty();
                std::string batch
                    = BuildRunCommand(worker.running->catalogIndex,
                                      worker.running->attempt.number,
                                      worker.tempDir,
                                      worker.running->target,
                                      recordSections);
                const std::size_t maxExtra = std::min<std::size_t>(
                    63,
                    queue_.size() / (maximumWorkers_ * 2));
                while (worker.pipeline.size() < maxExtra && !queue_.empty()
                       && CanPipeline(queue_.front()))
                {
                    Job next = std::move(queue_.front());
                    queue_.pop_front();
                    const std::size_t nextCatalogIndex
                        = plan_.tests[next.test].entry->index;
                    const std::size_t nextAttempt
                        = states_[next.test].result.attempts.size() + 1;
                    batch += BuildRunCommand(nextCatalogIndex,
                                             nextAttempt,
                                             worker.tempDir,
                                             true,
                                             recordSections);
                    worker.pipeline.push_back(std::move(next));
                }
                if (!worker.process->Input().Write(batch))
                {
                    // The worker died; its closed output reports it.
                }
            }

            void
            Assign(Worker &worker, Job job, bool sendCommand = true)
            {
                const PlannedTest &planned = plan_.tests[job.test];
                for (const auto &resource : planned.entry->resources)
                {
                    heldResources_.insert(resource);
                }
                if (planned.entry->serial)
                {
                    serialRunning_ = true;
                }
                worker.job = std::move(job);
                worker.step = 0;
                StartStep(worker, sendCommand);
            }

            void
            AssignPipelined(Worker &worker, Job job)
            {
                Assign(worker, std::move(job), false);
                SendPipelinedBatch(worker);
            }

            void
            ReleaseJob(Worker &worker)
            {
                if (!worker.job)
                {
                    return;
                }
                const PlannedTest &planned = plan_.tests[worker.job->test];
                for (const auto &resource : planned.entry->resources)
                {
                    heldResources_.erase(resource);
                }
                if (planned.entry->serial)
                {
                    serialRunning_ = false;
                }
                worker.job.reset();
                worker.running.reset();
            }

            // Results.

            /// An attempt of the job's target ended.
            void
            Complete(Worker &worker, Attempt attempt, std::size_t historyLength)
            {
                Job job = std::move(*worker.job);
                ReleaseJob(worker);
                auto &state = states_[job.test];
                --state.pendingJobs;
                if (IsFailure(attempt.outcome))
                {
                    PopulatePrecededBy(worker, historyLength, attempt);
                }
                if (job.kind == Job::Kind::kProbe)
                {
                    ProbeEnded(job, IsFailure(attempt.outcome));
                    return;
                }
                state.result.attempts.push_back(std::move(attempt));
                Decide(job.test);
            }

            /// What follows an attempt: a repeat, a retry, a bisection, or
            /// the verdict.
            void
            Decide(std::size_t position)
            {
                auto &state = states_[position];
                const auto &attempts = state.result.attempts;
                const Attempt &last = attempts.back();
                const PlannedTest &planned = plan_.tests[position];
                if (stopping_)
                {
                    Finish(position);
                    return;
                }
                if (state.benchmarking)
                {
                    // A process that fails ends it without a retry: numbers
                    // of the processes that happened to pass would not be
                    // those of the benchmark.
                    if (!IsFailure(last.outcome)
                        && last.outcome != Outcome::kSkipped
                        && state.benchProcessesLeft > 0)
                    {
                        --state.benchProcessesLeft;
                        EnqueueBenchProcess(position);
                        return;
                    }
                    Finish(position);
                    return;
                }
                if (state.repeatsLeft > 0)
                {
                    --state.repeatsLeft;
                    NotifyRetry(position);
                    Job job;
                    job.test = position;
                    Enqueue(std::move(job));
                    return;
                }
                const bool failed = IsFailure(last.outcome);
                const bool everFailed
                    = std::any_of(attempts.begin(),
                                  attempts.end(),
                                  [](const Attempt &attempt) {
                                      return IsFailure(attempt.outcome);
                                  });
                if (failed && state.retriesUsed < planned.retryLimit
                    && retryBudget_ > 0)
                {
                    bool retry = options_.retryMode == RetryMode::kAlways;
                    if (options_.retryMode == RetryMode::kAuto)
                    {
                        // One retry, alone in a fresh process, tells a
                        // deterministic failure from a flaky one and from
                        // one caused by a test before it. Beyond that only
                        // what is known to be unstable is worth more tries.
                        const bool unstable
                            = last.outcome == Outcome::kCrashed
                              || last.outcome == Outcome::kTimedOut
                              || planned.quarantined || planned.flakyHistory;
                        retry = state.retriesUsed == 0 || unstable;
                    }
                    if (retry)
                    {
                        ++state.retriesUsed;
                        --retryBudget_;
                        NotifyRetry(position);
                        Job job;
                        job.test = position;
                        job.fresh = true;
                        Enqueue(std::move(job));
                        return;
                    }
                }
                // A pass alone after a failure in company: flaky, or broken
                // by a test before it. A probe tells which.
                if (!failed && everFailed && options_.bisectOrder
                    && state.bisection.stage == Bisection::Stage::kNone)
                {
                    const Attempt *sharedFailure = nullptr;
                    for (const auto &attempt : attempts)
                    {
                        if (IsFailure(attempt.outcome)
                            && !attempt.precededBy.empty()
                            && attempt.outcome != Outcome::kTimedOut)
                        {
                            sharedFailure = &attempt;
                            break;
                        }
                    }
                    if (sharedFailure != nullptr && last.freshProcess)
                    {
                        std::vector<std::size_t> sequence;
                        for (const auto &key : sharedFailure->precededBy)
                        {
                            if (const TestEntry *entry = catalog_.Find(key))
                            {
                                sequence.push_back(entry->index);
                            }
                        }
                        if (!sequence.empty())
                        {
                            state.bisection.stage
                                = Bisection::Stage::kConfirming;
                            state.bisection.candidates = sequence;
                            StartProbe(position, sequence);
                            return;
                        }
                    }
                }
                // Only now is it known that a test without the tag has
                // benchmarks. All of its processes are still to come.
                if (options_.bench.processes > 1U
                    && last.outcome == Outcome::kPassed
                    && !last.benchmarkReports.empty()
                    && state.bisection.stage == Bisection::Stage::kNone)
                {
                    state.benchmarking = true;
                    state.benchProcessesLeft = options_.bench.processes - 1U;
                    EnqueueBenchProcess(position);
                    return;
                }
                Finish(position);
            }

            void
            EnqueueBenchProcess(std::size_t position)
            {
                Job job;
                job.test = position;
                job.fresh = true;
                job.benchmarkProcess = true;
                Enqueue(std::move(job));
            }

            void
            StartProbe(std::size_t position, std::vector<std::size_t> sequence)
            {
                auto &bisection = states_[position].bisection;
                ++bisection.probes;
                bisection.probing = sequence;
                Job job;
                job.kind = Job::Kind::kProbe;
                job.test = position;
                job.before = sequence;
                job.fresh = true;
                job.probeSequence = std::move(sequence);
                Enqueue(std::move(job));
            }

            void
            ProbeEnded(const Job &job, bool failed)
            {
                const std::size_t position = job.test;
                auto &bisection = states_[position].bisection;
                if (bisection.stage == Bisection::Stage::kConfirming)
                {
                    if (!failed)
                    {
                        // It does not fail again after the same tests: flaky.
                        bisection.stage = Bisection::Stage::kDone;
                        Finish(position);
                        return;
                    }
                    bisection.reproduced = true;
                    bisection.stage = Bisection::Stage::kSearching;
                }
                else if (bisection.stage == Bisection::Stage::kSearching)
                {
                    if (failed)
                    {
                        bisection.candidates = bisection.probing;
                    }
                    else
                    {
                        std::vector<std::size_t> rest;
                        for (const std::size_t candidate : bisection.candidates)
                        {
                            if (std::find(bisection.probing.begin(),
                                          bisection.probing.end(),
                                          candidate)
                                == bisection.probing.end())
                            {
                                rest.push_back(candidate);
                            }
                        }
                        bisection.candidates = std::move(rest);
                    }
                }
                if (bisection.candidates.size() <= 1
                    || bisection.probes >= kMaximumProbes)
                {
                    if (bisection.candidates.size() == 1)
                    {
                        bisection.culprit = bisection.candidates.front();
                    }
                    bisection.stage = Bisection::Stage::kDone;
                    Finish(position);
                    return;
                }
                const auto half = bisection.candidates.size() / 2;
                StartProbe(position,
                           std::vector<std::size_t>(
                               bisection.candidates.begin(),
                               bisection.candidates.begin()
                                   + static_cast<std::ptrdiff_t>(half)));
            }

            void
            NotifyRetry(std::size_t position)
            {
                const auto &result = states_[position].result;
                if (events_.retrying && !result.attempts.empty())
                {
                    events_.retrying(result, result.attempts.back());
                }
            }

            /// Gives a test its verdict.
            void
            Finish(std::size_t position)
            {
                auto &state = states_[position];
                if (state.finished)
                {
                    return;
                }
                state.finished = true;
                TestResult &result = state.result;
                const auto &attempts = result.attempts;
                if (!attempts.empty())
                {
                    const Attempt *firstFailure = nullptr;
                    const Attempt *lastPass = nullptr;
                    for (const auto &attempt : attempts)
                    {
                        if (IsFailure(attempt.outcome)
                            && firstFailure == nullptr)
                        {
                            firstFailure = &attempt;
                        }
                        if (Passing(attempt.outcome))
                        {
                            lastPass = &attempt;
                        }
                    }
                    const auto &bisection = state.bisection;
                    if (bisection.reproduced && firstFailure != nullptr)
                    {
                        // Broken by state another test leaves behind: a real
                        // defect that a retry must not hide.
                        result.outcome = firstFailure->outcome;
                        result.category = firstFailure->category;
                        std::string finding
                            = "fails only after other tests in the same "
                              "process and passes alone";
                        if (bisection.culprit)
                        {
                            finding
                                += "; it fails after '"
                                   + catalog_.Tests()[*bisection.culprit].name
                                   + "', which leaves state behind";
                        }
                        result.analysis.insert(result.analysis.begin(),
                                               finding);
                    }
                    else if (state.benchmarking
                             && IsFailure(attempts.back().outcome))
                    {
                        // Not flaky: every process has to pass.
                        result.outcome = attempts.back().outcome;
                        result.category = attempts.back().category;
                        result.analysis.insert(
                            result.analysis.begin(),
                            "a process of --bench-processes failed");
                    }
                    else if (firstFailure != nullptr && lastPass != nullptr)
                    {
                        result.flaky = true;
                        result.outcome = lastPass->outcome;
                        result.category = FailureCategory::kNone;
                        result.analysis.insert(
                            result.analysis.begin(),
                            "flaky: failed with "
                                + std::string{ CategoryName(
                                    firstFailure->category) }
                                + " and passed on attempt "
                                + std::to_string(lastPass->number));
                    }
                    else
                    {
                        result.outcome = attempts.back().outcome;
                        result.category = attempts.back().category;
                    }
                }
                if (hasDependencies_ && !Satisfies(result.outcome))
                {
                    dependencyStateChanged_ = true;
                }
                if (result.FailsRun())
                {
                    ++failedTests_;
                    if (options_.failFast > 0
                        && failedTests_ >= options_.failFast && !stopping_)
                    {
                        stopping_ = true;
                        notes_.push_back("stopped after "
                                         + std::to_string(failedTests_)
                                         + " failed test(s) (--fail-fast)");
                    }
                }
                if (events_.testFinished)
                {
                    events_.testFinished(result);
                }
            }

            // Messages.

            static bool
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
            static bool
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

            static bool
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

            void
            HandleLine(Worker &worker, std::string_view line)
            {
                std::size_t fastPassed = 0;
                std::size_t fastFailed = 0;
                std::int64_t fastDuration = 0;
                if (ParseFastPassedEnd(line,
                                       fastPassed,
                                       fastFailed,
                                       fastDuration))
                {
                    if (!worker.running || worker.timeoutProbed)
                    {
                        return;
                    }
                    Attempt &attempt = worker.running->attempt;
                    attempt.outcome = worker.running->fatal ? Outcome::kCrashed
                                                            : Outcome::kPassed;
                    attempt.category = worker.running->fatal
                                           ? FailureCategory::kCrash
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
                        AppendBounded(worker.running->attempt.processOutput,
                                      output);
                    }
                    return;
                }
                HandleMessage(worker, *parsed);
            }

            void
            HandleMessage(Worker &worker, const JsonValue &message)
            {
                const std::string &kind = message["t"].AsString();
                if (kind == "hello")
                {
                    const std::string &identity
                        = message["identity"].AsString();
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
            StepEnded(Worker &worker)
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
                Complete(worker,
                         std::move(running.attempt),
                         running.historyLength);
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
            Quit(Worker &worker) const
            {
                if (worker.quitting || options_.inProcess)
                {
                    return;
                }
                worker.quitting = true;
                static_cast<void>(worker.process->Input().Write(
                    Message("quit").ToString() + "\n"));
                worker.process->Input().Close();
            }

            void
            KillWorker(Worker &worker)
            {
                worker.quitting = true;
                if (worker.process)
                {
                    worker.process->Kill();
                }
            }

            /// A worker's output closed: it ended, on purpose or not.
            void
            WorkerEnded(Worker &worker)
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
                        std::string note = "workers could not start ("
                                           + status->Describe() + ")";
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
                        Complete(worker,
                                 std::move(attempt),
                                 running.historyLength);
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
            CoverageProfileFor(const Job &job) const
            {
                if (options_.coverageDirectory.empty()
                    || job.kind != Job::Kind::kAttempt || !job.before.empty())
                {
                    return {};
                }
                const std::size_t catalogIndex
                    = plan_.tests[job.test].entry->index;
                const std::size_t attempt
                    = states_[job.test].result.attempts.size() + 1;
                return (std::filesystem::path{ options_.coverageDirectory }
                        / "profiles"
                        / ("t" + std::to_string(catalogIndex) + "-a"
                           + std::to_string(attempt)))
                    .string();
            }

            Worker *
            SpawnWorker(bool dedicated,
                        std::optional<std::uint32_t> seed,
                        std::string coverageProfile = {},
                        bool startProgram = false)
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
                child.environment.emplace_back("CATCH3_WORKER",
                                               std::to_string(id));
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
                              : (std::filesystem::path{
                                     options_.coverageDirectory }
                                 / "profiles"
                                 / ("other-w" + std::to_string(id)))
                                    .string();
                    child.environment.emplace_back("LLVM_PROFILE_FILE",
                                                   base + ".profraw");
                    child.environment.emplace_back("GCOV_PREFIX",
                                                   base + ".gcov");
                }
                child.keptEnvironment = options_.passedEnvironment;
                bool forked = false;
                Expected<std::unique_ptr<ChildProcess>> process
                    = Error{ "uninitialized" };
#if !defined(_WIN32)
                if (!startProgram && canForkWorkers_
                    && IsSingleThreadedProcess())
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
                        return RunForkedWorker(workerOptions,
                                               catalog_,
                                               programName_);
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
                            = raw->process->Errors().Read(buffer,
                                                          sizeof(buffer));
                        if (count <= 0)
                        {
                            break;
                        }
                        Push({ raw->id,
                               Event::Kind::kErrors,
                               std::string(buffer,
                                           static_cast<std::size_t>(count)) });
                    }
                    Push({ raw->id, Event::Kind::kErrorsClosed, {} });
                });
#endif
                workers_.push_back(std::move(worker));
                return raw;
            }

#if defined(_WIN32)
            void
            Push(Event event)
            {
                {
                    const std::scoped_lock lock{ eventMutex_ };
                    eventQueue_.push_back(std::move(event));
                }
                eventReady_.notify_one();
            }
#endif

            Worker *
            FindWorker(std::size_t id)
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
            Dispatch()
            {
                if (stopping_)
                {
                    return;
                }
                while (true)
                {
                    // An idle, ready, shared worker takes the next job that
                    // may share a process; otherwise a new worker starts if
                    // there is room.
                    std::size_t live = 0;
                    Worker *idle = nullptr;
                    for (auto &worker : workers_)
                    {
                        if (worker->quitting)
                        {
                            continue;
                        }
                        ++live;
                        if (worker->ready && !worker->job && !worker->dedicated
                            && idle == nullptr)
                        {
                            idle = worker.get();
                        }
                    }
                    auto job = TakeRunnable();
                    if (!job)
                    {
                        return;
                    }
                    const PlannedTest &planned = plan_.tests[job->test];
                    // A coverage run gives every attempt a process of its
                    // own: the profile a process writes at exit is then the
                    // coverage of that one test.
                    const bool fresh = job->fresh || options_.isolate
                                       || planned.entry->isolated
                                       || !options_.coverageDirectory.empty();
                    if (!fresh && idle != nullptr)
                    {
                        if (CanPipeline(*job))
                        {
                            AssignPipelined(*idle, std::move(*job));
                        }
                        else
                        {
                            Assign(*idle, std::move(*job));
                        }
                        continue;
                    }
                    if (live >= maximumWorkers_)
                    {
                        if (fresh && idle != nullptr)
                        {
                            // Make room: an idle shared worker gives way.
                            Quit(*idle);
                        }
                        queue_.push_front(std::move(*job));
                        return;
                    }
                    Worker *worker = SpawnWorker(fresh,
                                                 job->seed,
                                                 CoverageProfileFor(*job),
                                                 job->benchmarkProcess);
                    if (worker == nullptr)
                    {
                        queue_.push_front(std::move(*job));
                        return;
                    }
                    // The job waits until the worker says hello.
                    worker->job = std::move(*job);
                    worker->step = 0;
                    pendingStart_.push_back(worker->id);
                    const PlannedTest &assigned
                        = plan_.tests[worker->job->test];
                    for (const auto &resource : assigned.entry->resources)
                    {
                        heldResources_.insert(resource);
                    }
                    if (assigned.entry->serial)
                    {
                        serialRunning_ = true;
                    }
                }
            }

            void
            StartPending()
            {
                for (auto id = pendingStart_.begin();
                     id != pendingStart_.end();)
                {
                    Worker *worker = FindWorker(*id);
                    if (worker == nullptr || !worker->job)
                    {
                        id = pendingStart_.erase(id);
                        continue;
                    }
                    if (worker->ready)
                    {
                        if (!worker->dedicated && CanPipeline(*worker->job))
                        {
                            StartStep(*worker, false);
                            SendPipelinedBatch(*worker);
                        }
                        else
                        {
                            StartStep(*worker);
                        }
                        id = pendingStart_.erase(id);
                        continue;
                    }
                    ++id;
                }
            }

            void
            CheckDeadlines()
            {
                const auto now = Clock::now();
                for (auto &worker : workers_)
                {
                    if (worker->running && !worker->killedForTimeout
                        && now >= worker->running->deadline)
                    {
#if !defined(_WIN32)
                        if (!worker->timeoutProbed)
                        {
                            worker->timeoutProbed = true;
                            worker->killDeadline = now + milliseconds{ 50 };
                            if (worker->process
                                && worker->process->Signal(SIGUSR1))
                            {
                                continue;
                            }
                        }
                        if (now < worker->killDeadline)
                        {
                            continue;
                        }
#endif
                        worker->killedForTimeout = true;
                        Attempt &attempt = worker->running->attempt;
                        attempt.durationMicroseconds
                            = Microseconds(now - worker->running->start);
                        KillWorker(*worker);
                    }
                    else if (!worker->ready && !worker->quitting
                             && now - worker->started > kStartupTimeout)
                    {
                        worker->startupOutput
                            += "\n(no answer within 60 seconds)";
                        KillWorker(*worker);
                    }
                }
            }

            Clock::time_point
            NextDeadline() const
            {
                auto deadline = Clock::now() + milliseconds{ 500 };
                for (const auto &worker : workers_)
                {
                    if (worker->running)
                    {
                        deadline
                            = std::min(deadline, worker->running->deadline);
                        if (worker->timeoutProbed)
                        {
                            deadline = std::min(deadline, worker->killDeadline);
                        }
                    }
                }
                return deadline;
            }

            bool
            Done() const
            {
                if (!workers_.empty())
                {
                    return false;
                }
                if (infrastructureFailed_ || stopping_)
                {
                    return true;
                }
                return queue_.empty();
            }

            void
            RunInWorkers()
            {
                while (true)
                {
                    SettleBlocked();
                    if (stopping_ || infrastructureFailed_)
                    {
                        // Queued work will not start; running work finishes.
                        for (const auto &job : queue_)
                        {
                            --states_[job.test].pendingJobs;
                        }
                        queue_.clear();
                        for (auto &worker : workers_)
                        {
                            if (!worker->job)
                            {
                                Quit(*worker);
                            }
                        }
                    }
                    Dispatch();
                    StartPending();
                    // Idle workers with nothing left to do go home.
                    if (queue_.empty())
                    {
                        for (auto &worker : workers_)
                        {
                            if (worker->ready && !worker->job)
                            {
                                Quit(*worker);
                            }
                        }
                    }
                    if (Done())
                    {
                        break;
                    }
#if defined(_WIN32)
                    std::deque<Event> events;
                    {
                        std::unique_lock lock{ eventMutex_ };
                        eventReady_.wait_until(lock, NextDeadline(), [&] {
                            return !eventQueue_.empty();
                        });
                        events.swap(eventQueue_);
                    }
                    for (auto &event : events)
                    {
                        Handle(event);
                    }
#else
                    PollWorkers();
#endif
                    CheckDeadlines();
                    Reap();
                    if (queue_.empty() && workers_.empty())
                    {
                        // Probes and retries may have been queued by the
                        // last events; the loop picks them up.
                        SettleBlocked();
                        if (queue_.empty())
                        {
                            break;
                        }
                    }
                }
            }

            void
            HandleErrors(Worker &worker, std::string_view text)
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
            PollWorkers()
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
                    if (!worker->outputClosed
                        && worker->process->Output().IsOpen())
                    {
                        fds.push_back(
                            { static_cast<int>(
                                  worker->process->Output().NativeHandle()),
                              POLLIN,
                              0 });
                        targets.emplace_back(worker->id, true);
                    }
                    if (!worker->errorsClosed
                        && worker->process->Errors().IsOpen())
                    {
                        fds.push_back(
                            { static_cast<int>(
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
                                std::chrono::duration_cast<milliseconds>(
                                    deadline - now)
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
                            || (static_cast<unsigned>(fds[i].revents)
                                & readyMask)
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
                            const auto count = worker->process->Output().Read(
                                buffer,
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
                                const auto nl
                                    = worker->outputBuffer.find('\n', start);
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
                                HandleLine(
                                    *worker,
                                    std::string_view{
                                        worker->outputBuffer.data() + start,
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
                            const auto count = worker->process->Errors().Read(
                                buffer,
                                sizeof(buffer));
                            if (count <= 0)
                            {
                                worker->process->Errors().Close();
                                worker->errorsClosed = true;
                                continue;
                            }
                            HandleErrors(*worker,
                                         std::string_view(
                                             buffer,
                                             static_cast<std::size_t>(count)));
                        }
                    }
                }
            }
#else
            void
            Handle(Event &event)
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
            Reap()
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

            void
            RunInProcess()
            {
                Worker local;
                local.id = 0;
                local.ready = true;
                local.tempDir = (temporaryRoot_ / "w0").string();
                workersStarted_ = 1;
                {
                    TestExecutor executor{
                        options_,
                        catalog_,
                        programName_,
                        [&](const JsonValue &message) {
                            HandleMessage(local, message);
                        },
                        [&](TestEndEvent &&end) {
                            if (!local.running)
                            {
                                return;
                            }
                            Attempt &attempt = local.running->attempt;
                            attempt.outcome = local.running->fatal
                                                  ? Outcome::kCrashed
                                                  : end.outcome;
                            attempt.category = local.running->fatal
                                                   ? FailureCategory::kCrash
                                                   : end.category;
                            attempt.assertionsPassed = end.assertionsPassed;
                            attempt.assertionsFailed = end.assertionsFailed;
                            attempt.durationMicroseconds
                                = end.durationMicroseconds;
                            attempt.standardOutput
                                = std::move(end.standardOutput);
                            attempt.standardError
                                = std::move(end.standardError);
                            if (!end.keptTemp.empty())
                            {
                                attempt.temporaryDirectory
                                    = std::move(end.keptTemp);
                            }
                            if (!local.running->fatal)
                            {
                                StepEnded(local);
                            }
                        }
                    };
                    while (true)
                    {
                        SettleBlocked();
                        if (stopping_)
                        {
                            break;
                        }
                        auto job = TakeRunnable();
                        if (!job)
                        {
                            break;
                        }
                        Assign(local, std::move(*job));
                        while (local.running)
                        {
                            const auto index = local.running->catalogIndex;
                            const auto number = local.running->attempt.number;
                            const bool keepTemp = local.running->target;
                            const bool recordSections
                                = !options_.jsonPath.empty()
                                  || !options_.tracePath.empty();
                            executor.Run(index,
                                         number,
                                         local.tempDir,
                                         keepTemp,
                                         recordSections);
                            // Run() ends the step through `local`, which
                            // Cppcheck does not follow.
                            // cppcheck-suppress-begin knownConditionTrueFalse
                            if (local.running
                                && local.running->catalogIndex == index
                                && local.running->attempt.number == number)
                            // cppcheck-suppress-end knownConditionTrueFalse
                            {
                                // The test reported no end: count it as failed
                                // rather than wait for it forever.
                                local.running->attempt.outcome
                                    = Outcome::kFailed;
                                StepEnded(local);
                            }
                        }
                    }
                }
#if !defined(_WIN32)
                if (::rmdir(local.tempDir.c_str()) != 0)
                {
                    std::error_code error;
                    std::filesystem::remove_all(local.tempDir, error);
                }
#else
                std::error_code error;
                std::filesystem::remove_all(local.tempDir, error);
#endif
                for (const auto &job : queue_)
                {
                    --states_[job.test].pendingJobs;
                }
                queue_.clear();
            }

            const Options &options_;
            const Plan &plan_;
            const Catalog &catalog_;
            std::string program_;
            std::string programName_;
            const SchedulerEvents &events_;
            Clock::time_point runStart_;
            std::filesystem::path temporaryRoot_;
            std::size_t maximumWorkers_ = 1;
            std::size_t retryBudget_ = 0;
            bool hasDependencies_ = false;
            bool dependencyStateChanged_ = false;
            bool canForkWorkers_ = false;
            std::vector<TestState> states_;
            std::deque<Job> queue_;
            std::vector<std::unique_ptr<Worker>> workers_;
            std::vector<std::size_t> pendingStart_;
            std::set<std::string> heldResources_;
            bool serialRunning_ = false;
            std::size_t workersStarted_ = 0;
            std::size_t startupFailures_ = 0;
            std::string lastStartupOutput_;
            bool infrastructureFailed_ = false;
            bool stopping_ = false;
            std::size_t failedTests_ = 0;
            std::vector<std::string> notes_;
#if defined(_WIN32)
            std::mutex eventMutex_;
            std::condition_variable eventReady_;
            std::deque<Event> eventQueue_;
#endif
        };
    } // namespace

    ScheduleOutcome
    RunPlan(const Options &options,
            const Plan &plan,
            const Catalog &catalog,
            const std::string &program,
            const std::string &programName,
            const SchedulerEvents &events)
    {
        Scheduler scheduler{ options, plan,        catalog,
                             program, programName, events };
        return scheduler.Run();
    }
} // namespace Progmasoft::Catch3::Runner
