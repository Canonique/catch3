// Copyright (c) 2026 Progmasoft.
// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "SchedulerClass.hpp"

namespace Progmasoft::Catch3::Runner::Scheduling
{
    void
    Scheduler::PopulatePrecededBy(const Worker &worker,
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

    // Results.
    /// An attempt of the job's target ended.
    void
    Scheduler::Complete(Worker &worker,
                        Attempt attempt,
                        std::size_t historyLength)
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
    Scheduler::Decide(std::size_t position)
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
            if (!IsFailure(last.outcome) && last.outcome != Outcome::kSkipped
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
                const bool unstable = last.outcome == Outcome::kCrashed
                                      || last.outcome == Outcome::kTimedOut
                                      || planned.quarantined
                                      || planned.flakyHistory;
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
                if (IsFailure(attempt.outcome) && !attempt.precededBy.empty()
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
                    state.bisection.stage = Bisection::Stage::kConfirming;
                    state.bisection.candidates = sequence;
                    StartProbe(position, sequence);
                    return;
                }
            }
        }
        // Only now is it known that a test without the tag has
        // benchmarks. All of its processes are still to come.
        if (options_.bench.processes > 1U && last.outcome == Outcome::kPassed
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
    Scheduler::EnqueueBenchProcess(std::size_t position)
    {
        Job job;
        job.test = position;
        job.fresh = true;
        job.benchmarkProcess = true;
        Enqueue(std::move(job));
    }

    void
    Scheduler::StartProbe(std::size_t position,
                          std::vector<std::size_t> sequence)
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
    Scheduler::ProbeEnded(const Job &job, bool failed)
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
        StartProbe(
            position,
            std::vector<std::size_t>(bisection.candidates.begin(),
                                     bisection.candidates.begin()
                                         + static_cast<std::ptrdiff_t>(half)));
    }

    void
    Scheduler::NotifyRetry(std::size_t position)
    {
        const auto &result = states_[position].result;
        if (events_.retrying && !result.attempts.empty())
        {
            events_.retrying(result, result.attempts.back());
        }
    }

    /// Gives a test its verdict.
    void
    Scheduler::Finish(std::size_t position)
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
                if (IsFailure(attempt.outcome) && firstFailure == nullptr)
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
                    finding += "; it fails after '"
                               + catalog_.Tests()[*bisection.culprit].name
                               + "', which leaves state behind";
                }
                result.analysis.insert(result.analysis.begin(), finding);
            }
            else if (state.benchmarking && IsFailure(attempts.back().outcome))
            {
                // Not flaky: every process has to pass.
                result.outcome = attempts.back().outcome;
                result.category = attempts.back().category;
                result.analysis.insert(result.analysis.begin(),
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
                        + std::string{ CategoryName(firstFailure->category) }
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
            if (options_.failFast > 0 && failedTests_ >= options_.failFast
                && !stopping_)
            {
                stopping_ = true;
                notes_.push_back("stopped after " + std::to_string(failedTests_)
                                 + " failed test(s) (--fail-fast)");
            }
        }
        if (events_.testFinished)
        {
            events_.testFinished(result);
        }
    }
} // namespace Progmasoft::Catch3::Runner::Scheduling
