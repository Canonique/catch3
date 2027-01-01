// Copyright (c) 2026 Progmasoft.
// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>

#if !defined(_WIN32)
#    include <csignal>
#    include <unistd.h>
#endif

#include "Execution.hpp"
#include "Files.hpp"
#include "Process.hpp"
#include "Protocol.hpp"
#include "ResultsJson.hpp"
#include "SchedulerClass.hpp"
#include "TemporaryDirectory.hpp"

namespace Progmasoft::Catch3::Runner::Scheduling
{
    using std::chrono::milliseconds;

    Scheduler::Scheduler(const Options &options,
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
        canForkWorkers_
            = options.coverageDirectory.empty() && IsSingleThreadedProcess();
        states_.resize(plan.tests.size());
        for (std::size_t position = 0; position < plan.tests.size(); ++position)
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
            result.predictedFailureProbability = planned.failureProbability;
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
    Scheduler::Run()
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
            else if (options_.bench.processes > 1U && planned.entry->benchmark)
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
                    state.result.category = FailureCategory::kInfrastructure;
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

    // Queue and dispatch.
    void
    Scheduler::Enqueue(Job job)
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
    Scheduler::DependenciesSettled(std::size_t position) const
    {
        for (const std::size_t dependency : plan_.tests[position].dependencies)
        {
            if (!states_[dependency].finished)
            {
                return false;
            }
        }
        return true;
    }

    bool
    Scheduler::ResourcesFree(std::size_t position) const
    {
        for (const auto &resource : plan_.tests[position].entry->resources)
        {
            if (heldResources_.count(resource) > 0)
            {
                return false;
            }
        }
        return true;
    }

    std::size_t
    Scheduler::RunningCount() const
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
    Scheduler::TakeRunnable()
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
    Scheduler::SettleBlocked()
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
                        if (state.finished && !Satisfies(state.result.outcome))
                        {
                            reason
                                = "depends on '" + state.result.name
                                  + "', which "
                                  + (state.result.outcome == Outcome::kBlocked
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
                    state.result.category = FailureCategory::kDependency;
                    state.result.analysis.insert(state.result.analysis.begin(),
                                                 reason);
                    Finish(position);
                    changed = true;
                }
            }
        }
    }

    bool
    Scheduler::CanPipeline(const Job &job) const
    {
        if (options_.inProcess || options_.isolate
            || !options_.coverageDirectory.empty() || options_.failFast > 0
            || job.kind != Job::Kind::kAttempt || job.fresh
            || !job.before.empty() || job.seed.has_value())
        {
            return false;
        }
        const PlannedTest &planned = plan_.tests[job.test];
        return planned.entry->resources.empty() && !planned.entry->serial
               && !planned.entry->isolated && planned.dependencies.empty();
    }

    /// Starts the next step of a worker's job.
    void
    Scheduler::StartStep(Worker &worker, bool sendCommand)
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
        attempt.benchmarkProcess = job.benchmarkProcess && target;
        attempt.seed = worker.seed.value_or(options_.seed);
        attempt.startMicroseconds = Microseconds(running.start - runStart_);
        if (target)
        {
            const PlannedTest &planned = plan_.tests[job.test];
            attempt.number = job.kind == Job::Kind::kAttempt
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
    Scheduler::SendPipelinedBatch(Worker &worker)
    {
        const bool recordSections
            = !options_.jsonPath.empty() || !options_.tracePath.empty();
        std::string batch = BuildRunCommand(worker.running->catalogIndex,
                                            worker.running->attempt.number,
                                            worker.tempDir,
                                            worker.running->target,
                                            recordSections);
        const std::size_t maxExtra
            = std::min<std::size_t>(63, queue_.size() / (maximumWorkers_ * 2));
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
    Scheduler::Assign(Worker &worker, Job job, bool sendCommand)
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
    Scheduler::AssignPipelined(Worker &worker, Job job)
    {
        Assign(worker, std::move(job), false);
        SendPipelinedBatch(worker);
    }

    void
    Scheduler::ReleaseJob(Worker &worker)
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

    void
    Scheduler::Dispatch()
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
            const PlannedTest &assigned = plan_.tests[worker->job->test];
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
    Scheduler::StartPending()
    {
        for (auto id = pendingStart_.begin(); id != pendingStart_.end();)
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
    Scheduler::CheckDeadlines()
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
                    if (worker->process && worker->process->Signal(SIGUSR1))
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
                worker->startupOutput += "\n(no answer within 60 seconds)";
                KillWorker(*worker);
            }
        }
    }

    Clock::time_point
    Scheduler::NextDeadline() const
    {
        auto deadline = Clock::now() + milliseconds{ 500 };
        for (const auto &worker : workers_)
        {
            if (worker->running)
            {
                deadline = std::min(deadline, worker->running->deadline);
                if (worker->timeoutProbed)
                {
                    deadline = std::min(deadline, worker->killDeadline);
                }
            }
        }
        return deadline;
    }

    bool
    Scheduler::Done() const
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
    Scheduler::RunInWorkers()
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
    Scheduler::RunInProcess()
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
                    attempt.outcome = local.running->fatal ? Outcome::kCrashed
                                                           : end.outcome;
                    attempt.category = local.running->fatal
                                           ? FailureCategory::kCrash
                                           : end.category;
                    attempt.assertionsPassed = end.assertionsPassed;
                    attempt.assertionsFailed = end.assertionsFailed;
                    attempt.durationMicroseconds = end.durationMicroseconds;
                    attempt.standardOutput = std::move(end.standardOutput);
                    attempt.standardError = std::move(end.standardError);
                    if (!end.keptTemp.empty())
                    {
                        attempt.temporaryDirectory = std::move(end.keptTemp);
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
                    const bool recordSections = !options_.jsonPath.empty()
                                                || !options_.tracePath.empty();
                    executor.Run(index,
                                 number,
                                 local.tempDir,
                                 keepTemp,
                                 recordSections);
                    // Run() ends the step through `local`, which
                    // Cppcheck does not follow.
                    // cppcheck-suppress-begin knownConditionTrueFalse
                    if (local.running && local.running->catalogIndex == index
                        && local.running->attempt.number == number)
                    // cppcheck-suppress-end knownConditionTrueFalse
                    {
                        // The test reported no end: count it as failed
                        // rather than wait for it forever.
                        local.running->attempt.outcome = Outcome::kFailed;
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
} // namespace Progmasoft::Catch3::Runner::Scheduling

namespace Progmasoft::Catch3::Runner
{

    ScheduleOutcome
    RunPlan(const Options &options,
            const Plan &plan,
            const Catalog &catalog,
            const std::string &program,
            const std::string &programName,
            const SchedulerEvents &events)
    {
        Scheduling::Scheduler scheduler{ options, plan,        catalog,
                                         program, programName, events };
        return scheduler.Run();
    }
} // namespace Progmasoft::Catch3::Runner
