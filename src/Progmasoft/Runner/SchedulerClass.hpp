// Copyright (c) 2026 Progmasoft.
// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// The scheduler of a run. Its members are defined by what they do:
// Scheduler.cpp queues and dispatches, SchedulerVerdicts.cpp says what
// follows an attempt, and SchedulerWorkers.cpp talks to the workers.

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "Protocol.hpp"
#include "Scheduler.hpp"
#include "SchedulerModel.hpp"

namespace Progmasoft::Catch3::Runner::Scheduling
{
    class Scheduler final
    {
    public:
        Scheduler(const Options &options,
                  const Plan &plan,
                  const Catalog &catalog,
                  std::string program,
                  std::string programName,
                  const SchedulerEvents &events);

        ScheduleOutcome
        Run();

    private:
        // Queue and dispatch.
        void
        Enqueue(Job job);

        /// Whether the dependencies of a test have their verdicts:
        /// returns false while one is still open.
        bool
        DependenciesSettled(std::size_t position) const;

        bool
        ResourcesFree(std::size_t position) const;

        std::size_t
        RunningCount() const;

        /// The next job that may start now, removed from the queue.
        std::optional<Job>
        TakeRunnable();

        /// Settles tests whose dependencies failed, and those left when
        /// the run stops early.
        void
        SettleBlocked();

        void
        PopulatePrecededBy(const Worker &worker,
                           std::size_t historyLength,
                           Attempt &attempt) const;

        bool
        CanPipeline(const Job &job) const;

        /// Starts the next step of a worker's job.
        void
        StartStep(Worker &worker, bool sendCommand = true);

        void
        SendPipelinedBatch(Worker &worker);

        void
        Assign(Worker &worker, Job job, bool sendCommand = true);

        void
        AssignPipelined(Worker &worker, Job job);

        void
        ReleaseJob(Worker &worker);

        // Results.
        /// An attempt of the job's target ended.
        void
        Complete(Worker &worker, Attempt attempt, std::size_t historyLength);

        /// What follows an attempt: a repeat, a retry, a bisection, or
        /// the verdict.
        void
        Decide(std::size_t position);

        void
        EnqueueBenchProcess(std::size_t position);

        void
        StartProbe(std::size_t position, std::vector<std::size_t> sequence);

        void
        ProbeEnded(const Job &job, bool failed);

        void
        NotifyRetry(std::size_t position);

        /// Gives a test its verdict.
        void
        Finish(std::size_t position);

        // Messages.
        void
        HandleLine(Worker &worker, std::string_view line);

        void
        HandleMessage(Worker &worker, const JsonValue &message);

        /// The current step of a worker's job ended normally.
        void
        StepEnded(Worker &worker);

        void
        Quit(Worker &worker) const;

        void
        KillWorker(Worker &worker);

        /// A worker's output closed: it ended, on purpose or not.
        void
        WorkerEnded(Worker &worker);

        // Worker processes.
        /// Where the coverage profile of the next attempt of `job` goes,
        /// without its extension. Only an attempt that runs alone in its
        /// process gets one: a job that runs other tests first would
        /// count their lines as its own.
        std::string
        CoverageProfileFor(const Job &job) const;

        Worker *
        SpawnWorker(bool dedicated,
                    std::optional<std::uint32_t> seed,
                    std::string coverageProfile = {},
                    bool startProgram = false);

#if defined(_WIN32)
        void
        Push(Event event);
#endif

        Worker *
        FindWorker(std::size_t id);

        void
        Dispatch();

        void
        StartPending();

        void
        CheckDeadlines();

        Clock::time_point
        NextDeadline() const;

        bool
        Done() const;

        void
        RunInWorkers();

        void
        HandleErrors(Worker &worker, std::string_view text);

#if !defined(_WIN32)
        void
        PollWorkers();
#endif

#if defined(_WIN32)
        void
        Handle(Event &event);
#endif

        /// Collects workers whose streams have both closed.
        void
        Reap();

        void
        RunInProcess();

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
} // namespace Progmasoft::Catch3::Runner::Scheduling
