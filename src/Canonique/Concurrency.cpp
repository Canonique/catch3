// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Canonique/Catch3/Concurrency.hpp>
#include <Canonique/ConcurrencyRuntime.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace Canonique::Catch3
{
    std::string_view
    ToString(ConcurrencyDefectKind kind) noexcept
    {
        switch (kind)
        {
            case ConcurrencyDefectKind::kNone:
                return "none";
            case ConcurrencyDefectKind::kDeadlock:
                return "deadlock";
            case ConcurrencyDefectKind::kDataRace:
                return "data race";
            case ConcurrencyDefectKind::kLivelock:
                return "livelock";
            case ConcurrencyDefectKind::kInvariantViolation:
                return "invariant violation";
            case ConcurrencyDefectKind::kThreadException:
                return "thread exception";
            case ConcurrencyDefectKind::kLockMisuse:
                return "lock misuse";
        }
        return "unknown";
    }

    std::string
    FormatScheduleTrace(const std::vector<std::size_t> &trace)
    {
        std::ostringstream out;
        out << '[';
        constexpr std::size_t kMaxShown = 64;
        const std::size_t limit = (std::min)(trace.size(), kMaxShown);
        for (std::size_t index = 0; index < limit; ++index)
        {
            if (index > 0)
            {
                out << ", ";
            }
            out << trace[index];
        }
        if (trace.size() > kMaxShown)
        {
            out << ", ... (" << trace.size() << " steps total)";
        }
        out << ']';
        return out.str();
    }

    std::string
    DescribeConcurrencyResult(const ConcurrencyResult &result)
    {
        if (result.passed)
        {
            std::ostringstream out;
            out << "Concurrency check passed (" << result.schedulesExplored
                << " schedule(s)";
            if (result.exhaustive)
            {
                out << ", exhaustive";
            }
            out << ')';
            return out.str();
        }
        std::ostringstream out;
        out << "Concurrency defect (" << ToString(result.defect)
            << ") on schedule " << result.failingSchedule << " of "
            << result.schedulesExplored;
        if (!result.message.empty())
        {
            out << ": " << result.message;
        }
        if (!result.failingTrace.empty())
        {
            out << "\n  trace: " << FormatScheduleTrace(result.failingTrace);
        }
        if (result.replaySeed != 0)
        {
            out << "\n  seed: " << result.replaySeed;
        }
        return out.str();
    }

    namespace Detail
    {
        AbortScheduleException::~AbortScheduleException() = default;

        const char *
        AbortScheduleException::what() const noexcept
        {
            return "concurrency schedule aborted";
        }

        SchedulePolicy::~SchedulePolicy() = default;

        void
        VectorClock::EnsureSize(std::size_t count)
        {
            if (clocks.size() < count)
            {
                clocks.resize(count, 0);
            }
        }

        void
        VectorClock::Increment(std::size_t threadId)
        {
            EnsureSize(threadId + 1);
            ++clocks[threadId];
        }

        void
        VectorClock::MergeFrom(const VectorClock &other)
        {
            if (other.clocks.size() > clocks.size())
            {
                clocks.resize(other.clocks.size(), 0);
            }
            for (std::size_t index = 0; index < other.clocks.size(); ++index)
            {
                clocks[index] = (std::max)(clocks[index], other.clocks[index]);
            }
        }

        std::uint64_t
        VectorClock::At(std::size_t threadId) const noexcept
        {
            return threadId < clocks.size() ? clocks[threadId] : 0;
        }

        bool
        VectorClock::HappensBefore(const VectorClock &other) const noexcept
        {
            for (std::size_t index = 0; index < clocks.size(); ++index)
            {
                if (clocks[index] > other.At(index))
                {
                    return false;
                }
            }
            return true;
        }

        void
        ReportConcurrencyAssertionResult(
            const char *macroName,
            const Catch::SourceLineInfo &line,
            const char *expression,
            Catch::ResultDisposition::Flags disposition,
            const ConcurrencyResult &result)
        {
            Catch::AssertionHandler handler(macroName,
                                            line,
                                            expression,
                                            disposition);
            if (result.passed)
            {
                handler.handleExpr(Catch::ExprLhs<bool>(true));
            }
            else
            {
                handler.handleMessage(Catch::ResultWas::ExplicitFailure,
                                      DescribeConcurrencyResult(result));
            }
            handler.complete();
        }

        namespace
        {
            class DfsSchedulePolicy final: public SchedulePolicy
            {
            public:
                DfsSchedulePolicy(std::vector<DecisionPoint> &tree,
                                  std::size_t maxPreemptions)
                    : tree_(tree)
                    , maxPreemptions_(maxPreemptions)
                {}

                std::size_t
                ChooseNext(const std::vector<std::size_t> &runnable,
                           std::optional<std::size_t> lastThread,
                           std::size_t stepIndex) override
                {
                    if (stepIndex < tree_.size())
                    {
                        const auto &node = tree_[stepIndex];
                        if (node.chosenIndex < node.runnable.size())
                        {
                            const std::size_t chosen
                                = node.runnable[node.chosenIndex];
                            if (std::find(runnable.begin(),
                                          runnable.end(),
                                          chosen)
                                != runnable.end())
                            {
                                UpdatePreemptions(chosen, lastThread);
                                return chosen;
                            }
                        }
                        tree_.resize(stepIndex);
                    }

                    std::vector<std::size_t> ordered;
                    ordered.reserve(runnable.size());
                    const bool lastIsRunnable = lastThread.has_value()
                                                && std::find(runnable.begin(),
                                                             runnable.end(),
                                                             *lastThread)
                                                       != runnable.end();

                    if (lastIsRunnable)
                    {
                        ordered.push_back(*lastThread);
                    }
                    if (!lastIsRunnable || preemptionsUsed_ < maxPreemptions_)
                    {
                        for (const std::size_t threadId : runnable)
                        {
                            if (!lastIsRunnable || threadId != *lastThread)
                            {
                                ordered.push_back(threadId);
                            }
                        }
                    }

                    DecisionPoint point;
                    point.runnable = std::move(ordered);
                    point.chosenIndex = 0;
                    point.preemptionsBefore = preemptionsUsed_;
                    point.lastThreadBefore = lastThread;
                    const std::size_t chosen = point.runnable[0];
                    tree_.push_back(std::move(point));
                    UpdatePreemptions(chosen, lastThread);
                    return chosen;
                }

            private:
                void
                UpdatePreemptions(std::size_t chosen,
                                  std::optional<std::size_t> lastThread)
                {
                    if (lastThread.has_value() && *lastThread != chosen)
                    {
                        ++preemptionsUsed_;
                    }
                }

                std::vector<DecisionPoint> &tree_;
                std::size_t maxPreemptions_ = 0;
                std::size_t preemptionsUsed_ = 0;
            };

            class PctSchedulePolicy final: public SchedulePolicy
            {
            public:
                PctSchedulePolicy(std::size_t threadCount,
                                  std::size_t bugDepth,
                                  std::size_t estimatedSteps,
                                  std::uint64_t seed)
                    : priorities_(threadCount, 0)
                {
                    std::uint64_t rng = seed;
                    std::vector<std::size_t> permutation(threadCount);
                    for (std::size_t index = 0; index < threadCount; ++index)
                    {
                        permutation[index] = index;
                    }
                    for (std::size_t index = threadCount; index > 1; --index)
                    {
                        const std::size_t swapIndex = UniformIndex(rng, index);
                        std::swap(permutation[index - 1],
                                  permutation[swapIndex]);
                    }
                    const std::size_t base = bugDepth > 0 ? bugDepth : 1;
                    for (std::size_t rank = 0; rank < threadCount; ++rank)
                    {
                        priorities_[permutation[rank]] = base + rank;
                    }
                    const std::size_t changeCount
                        = bugDepth > 1 ? bugDepth - 1 : 0;
                    const std::size_t span
                        = estimatedSteps > 1 ? estimatedSteps : 16;
                    for (std::size_t index = 0; index < changeCount; ++index)
                    {
                        changePoints_.push_back(
                            { UniformIndex(rng, span), index });
                    }
                }

                std::size_t
                ChooseNext(const std::vector<std::size_t> &runnable,
                           std::optional<std::size_t>,
                           std::size_t stepIndex) override
                {
                    std::size_t best = runnable.front();
                    std::size_t bestPriority = priorities_[best];
                    for (const std::size_t threadId : runnable)
                    {
                        if (priorities_[threadId] > bestPriority)
                        {
                            best = threadId;
                            bestPriority = priorities_[threadId];
                        }
                    }
                    for (const auto &changePoint : changePoints_)
                    {
                        if (changePoint.first == stepIndex)
                        {
                            priorities_[best] = changePoint.second;
                        }
                    }
                    return best;
                }

            private:
                std::vector<std::size_t> priorities_;
                std::vector<std::pair<std::size_t, std::size_t>> changePoints_;
            };

            class ReplaySchedulePolicy final: public SchedulePolicy
            {
            public:
                explicit ReplaySchedulePolicy(
                    const std::vector<std::size_t> &trace)
                    : trace_(trace)
                {}

                std::size_t
                ChooseNext(const std::vector<std::size_t> &runnable,
                           std::optional<std::size_t>,
                           std::size_t stepIndex) override
                {
                    if (stepIndex < trace_.size())
                    {
                        const std::size_t wanted = trace_[stepIndex];
                        if (std::find(runnable.begin(), runnable.end(), wanted)
                            != runnable.end())
                        {
                            return wanted;
                        }
                    }
                    return runnable.front();
                }

            private:
                const std::vector<std::size_t> &trace_;
            };
        } // namespace

        thread_local ConcurrencyRuntime *ConcurrencyRuntime::tlsRuntime
            = nullptr;
        thread_local std::optional<std::size_t> ConcurrencyRuntime::tlsThreadId;

        ConcurrencyRuntime *
        ActiveConcurrencyRuntime() noexcept
        {
            return ConcurrencyRuntime::tlsRuntime;
        }

        ConcurrencyRuntime::ConcurrencyRuntime(
            const std::vector<ConcurrencyModel::ThreadSpec> &specs,
            SchedulePolicy &policy,
            std::size_t maxSteps)
            : policy_(policy)
            , maxSteps_(maxSteps)
        {
            slots_.reserve(specs.size());
            for (std::size_t index = 0; index < specs.size(); ++index)
            {
                auto slot = std::make_unique<ThreadSlot>();
                slot->name = specs[index].name.empty()
                                 ? ("T" + std::to_string(index))
                                 : specs[index].name;
                slot->clock.EnsureSize(specs.size());
                slot->clock.Increment(index);
                slots_.push_back(std::move(slot));
            }
        }

        std::uint64_t
        ConcurrencyRuntime::AllocateResourceId()
        {
            return ++nextResourceId_;
        }

        std::size_t
        ConcurrencyRuntime::ThreadCount() const noexcept
        {
            return slots_.size();
        }

        std::string
        ConcurrencyRuntime::ThreadLabel(std::size_t threadId) const
        {
            if (threadId < slots_.size())
            {
                return slots_[threadId]->name;
            }
            return "T" + std::to_string(threadId);
        }

        VectorClock &
        ConcurrencyRuntime::CurrentClock(std::size_t threadId)
        {
            return slots_[threadId]->clock;
        }

        bool
        ConcurrencyRuntime::HasDefect() const noexcept
        {
            return defect_ != ConcurrencyDefectKind::kNone;
        }

        ConcurrencyDefectKind
        ConcurrencyRuntime::Defect() const noexcept
        {
            return defect_;
        }

        const std::string &
        ConcurrencyRuntime::DefectMessage() const noexcept
        {
            return defectMessage_;
        }

        const std::vector<std::size_t> &
        ConcurrencyRuntime::Trace() const noexcept
        {
            return trace_;
        }

        bool
        ConcurrencyRuntime::IsAborting() const
        {
            std::scoped_lock<std::mutex> lock(schedulerMutex_);
            return aborting_;
        }

        void
        ConcurrencyRuntime::Run(
            const std::vector<ConcurrencyModel::ThreadSpec> &specs)
        {
            std::vector<std::thread> workers;
            workers.reserve(specs.size());
            for (std::size_t index = 0; index < specs.size(); ++index)
            {
                workers.emplace_back([this, index, &specs] {
                    WorkerEntry(index, specs[index].body);
                });
            }

            {
                std::unique_lock<std::mutex> lock(schedulerMutex_);
                readyCondVar_.wait(lock, [this, count = specs.size()] {
                    return registeredCount_ == count;
                });

                while (!aborting_)
                {
                    std::vector<std::size_t> runnable;
                    std::size_t finishedCount = 0;
                    for (std::size_t index = 0; index < slots_.size(); ++index)
                    {
                        if (slots_[index]->status == ThreadStatus::kRunnable)
                        {
                            runnable.push_back(index);
                        }
                        else if (slots_[index]->status
                                 == ThreadStatus::kFinished)
                        {
                            ++finishedCount;
                        }
                    }

                    if (finishedCount == slots_.size())
                    {
                        break;
                    }

                    if (runnable.empty())
                    {
                        RecordDeadlockLocked();
                        break;
                    }

                    if (stepCount_ >= maxSteps_)
                    {
                        defect_ = ConcurrencyDefectKind::kLivelock;
                        defectMessage_ = "exceeded maximum scheduling steps ("
                                         + std::to_string(maxSteps_)
                                         + ") without completing";
                        break;
                    }

                    const std::size_t chosen
                        = policy_.ChooseNext(runnable, lastChosen_, stepCount_);
                    trace_.push_back(chosen);
                    lastChosen_ = chosen;
                    ++stepCount_;

                    activeThread_ = chosen;
                    slots_[chosen]->myTurn = true;
                    slots_[chosen]->turnCondVar.notify_one();

                    schedulerCondVar_.wait(lock, [this] {
                        return !activeThread_.has_value();
                    });
                }

                aborting_ = true;
                for (const auto &slot : slots_)
                {
                    slot->myTurn = true;
                    slot->turnCondVar.notify_all();
                }
            }

            for (auto &worker : workers)
            {
                if (worker.joinable())
                {
                    worker.join();
                }
            }
        }

        void
        ConcurrencyRuntime::YieldFromWorker(std::size_t threadId)
        {
            std::unique_lock<std::mutex> lock(schedulerMutex_);
            if (aborting_)
            {
                ThrowOrAbort(AbortScheduleException{});
            }
            slots_[threadId]->clock.Increment(threadId);
            slots_[threadId]->status = ThreadStatus::kRunnable;
            slots_[threadId]->myTurn = false;
            activeThread_.reset();
            schedulerCondVar_.notify_one();

            slots_[threadId]->turnCondVar.wait(lock, [this, threadId] {
                return aborting_ || slots_[threadId]->myTurn;
            });
            // Another thread may set aborting_ while turnCondVar releases
            // schedulerMutex_.
            // cppcheck-suppress knownConditionTrueFalse
            if (aborting_)
            {
                ThrowOrAbort(AbortScheduleException{});
            }
        }

        void
        ConcurrencyRuntime::BlockWorker(std::size_t threadId,
                                        WaitKind kind,
                                        std::uint64_t resourceId,
                                        std::string resourceName,
                                        std::optional<std::size_t> owner)
        {
            std::unique_lock<std::mutex> lock(schedulerMutex_);
            if (aborting_)
            {
                ThrowOrAbort(AbortScheduleException{});
            }
            auto &slot = *slots_[threadId];
            slot.status = ThreadStatus::kBlocked;
            slot.waitingKind = kind;
            slot.waitingResource = resourceId;
            slot.waitingResourceName = std::move(resourceName);
            slot.waitingOnOwner = owner;
            slot.myTurn = false;

            if (kind == WaitKind::kMutex && owner.has_value())
            {
                if (auto cycle = FindWaitForCycleLocked(threadId))
                {
                    defect_ = ConcurrencyDefectKind::kDeadlock;
                    defectMessage_ = *cycle;
                    aborting_ = true;
                }
            }

            activeThread_.reset();
            schedulerCondVar_.notify_one();

            slot.turnCondVar.wait(lock, [this, threadId] {
                return aborting_ || slots_[threadId]->myTurn;
            });
            slot.waitingKind = WaitKind::kNone;
            slot.waitingResource = 0;
            slot.waitingResourceName.clear();
            slot.waitingOnOwner.reset();
            if (aborting_)
            {
                ThrowOrAbort(AbortScheduleException{});
            }
        }

        void
        ConcurrencyRuntime::UnblockResourceWaiters(
            WaitKind kind,
            std::uint64_t resourceId,
            std::optional<std::size_t> specificThread)
        {
            std::scoped_lock<std::mutex> lock(schedulerMutex_);
            for (std::size_t index = 0; index < slots_.size(); ++index)
            {
                auto &slot = *slots_[index];
                if (slot.status == ThreadStatus::kBlocked
                    && slot.waitingKind == kind
                    && slot.waitingResource == resourceId
                    && (!specificThread.has_value()
                        || *specificThread == index))
                {
                    slot.status = ThreadStatus::kRunnable;
                    slot.waitingKind = WaitKind::kNone;
                    slot.waitingResource = 0;
                    slot.waitingResourceName.clear();
                    slot.waitingOnOwner.reset();
                }
            }
        }

        void
        ConcurrencyRuntime::FailSchedule(ConcurrencyDefectKind kind,
                                         std::string message)
        {
            {
                std::scoped_lock<std::mutex> lock(schedulerMutex_);
                if (defect_ == ConcurrencyDefectKind::kNone)
                {
                    defect_ = kind;
                    defectMessage_ = std::move(message);
                }
                aborting_ = true;
            }
            ThrowOrAbort(AbortScheduleException{});
        }

        void
        ConcurrencyRuntime::RecordMutexOwner(std::uint64_t resourceId,
                                             std::optional<std::size_t> owner)
        {
            std::scoped_lock<std::mutex> lock(schedulerMutex_);
            if (owner.has_value())
            {
                mutexOwners_[resourceId] = *owner;
            }
            else
            {
                mutexOwners_.erase(resourceId);
            }
        }

        std::optional<std::size_t>
        ConcurrencyRuntime::MutexOwner(std::uint64_t resourceId) const
        {
            std::scoped_lock<std::mutex> lock(schedulerMutex_);
            const auto iterator = mutexOwners_.find(resourceId);
            if (iterator == mutexOwners_.end())
            {
                return std::nullopt;
            }
            return iterator->second;
        }

        void
        ConcurrencyRuntime::WorkerEntry(std::size_t threadId,
                                        const std::function<void()> &body)
        {
            tlsRuntime = this;
            tlsThreadId = threadId;
            {
                std::unique_lock<std::mutex> lock(schedulerMutex_);
                ++registeredCount_;
                if (registeredCount_ == slots_.size())
                {
                    readyCondVar_.notify_one();
                }
                slots_[threadId]->turnCondVar.wait(lock, [this, threadId] {
                    return aborting_ || slots_[threadId]->myTurn;
                });
            }

            if (!aborting_)
            {
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
                try
                {
                    body();
                }
                catch (const AbortScheduleException &error)
                {
                    // Expected unwind when scheduler aborts a schedule.
                    (void)error;
                }
                catch (const std::exception &error)
                {
                    std::scoped_lock<std::mutex> lock(schedulerMutex_);
                    if (defect_ == ConcurrencyDefectKind::kNone)
                    {
                        defect_ = ConcurrencyDefectKind::kThreadException;
                        defectMessage_ = ThreadLabel(threadId)
                                         + " threw exception: " + error.what();
                    }
                    aborting_ = true;
                }
                catch (...)
                {
                    std::scoped_lock<std::mutex> lock(schedulerMutex_);
                    if (defect_ == ConcurrencyDefectKind::kNone)
                    {
                        defect_ = ConcurrencyDefectKind::kThreadException;
                        defectMessage_ = ThreadLabel(threadId)
                                         + " threw unknown exception";
                    }
                    aborting_ = true;
                }
#else
                body();
#endif
            }

            tlsRuntime = nullptr;
            tlsThreadId.reset();

            {
                std::scoped_lock<std::mutex> lock(schedulerMutex_);
                slots_[threadId]->status = ThreadStatus::kFinished;
                slots_[threadId]->myTurn = false;
                if (activeThread_.has_value() && *activeThread_ == threadId)
                {
                    activeThread_.reset();
                    schedulerCondVar_.notify_one();
                }
            }
        }

        std::optional<std::string>
        ConcurrencyRuntime::FindWaitForCycleLocked(
            std::size_t startThreadId) const
        {
            std::vector<std::size_t> path;
            std::set<std::size_t> visited;
            std::size_t current = startThreadId;
            while (true)
            {
                path.push_back(current);
                visited.insert(current);
                const auto &slot = *slots_[current];
                if (slot.status != ThreadStatus::kBlocked
                    || slot.waitingKind != WaitKind::kMutex)
                {
                    return std::nullopt;
                }
                const auto ownerIterator
                    = mutexOwners_.find(slot.waitingResource);
                if (ownerIterator == mutexOwners_.end())
                {
                    return std::nullopt;
                }
                const std::size_t next = ownerIterator->second;
                if (next == startThreadId)
                {
                    std::ostringstream out;
                    out << "wait-for cycle detected: ";
                    for (const std::size_t threadId : path)
                    {
                        const std::string &resource
                            = slots_[threadId]->waitingResourceName;
                        out << ThreadLabel(threadId) << " waits for "
                            << (resource.empty() ? "mutex" : resource)
                            << " -> ";
                    }
                    out << ThreadLabel(startThreadId);
                    return out.str();
                }
                if (visited.count(next) != 0)
                {
                    return std::nullopt;
                }
                current = next;
            }
        }

        void
        ConcurrencyRuntime::RecordDeadlockLocked()
        {
            defect_ = ConcurrencyDefectKind::kDeadlock;
            for (std::size_t index = 0; index < slots_.size(); ++index)
            {
                if (slots_[index]->status == ThreadStatus::kBlocked
                    && slots_[index]->waitingKind == WaitKind::kMutex)
                {
                    if (auto cycle = FindWaitForCycleLocked(index))
                    {
                        defectMessage_ = *cycle;
                        aborting_ = true;
                        return;
                    }
                }
            }
            std::ostringstream out;
            out << "all remaining threads are blocked: ";
            bool first = true;
            for (std::size_t index = 0; index < slots_.size(); ++index)
            {
                if (slots_[index]->status == ThreadStatus::kBlocked)
                {
                    if (!first)
                    {
                        out << ", ";
                    }
                    first = false;
                    out << ThreadLabel(index) << " waiting on "
                        << (slots_[index]->waitingResourceName.empty()
                                ? "primitive"
                                : slots_[index]->waitingResourceName);
                }
            }
            defectMessage_ = out.str();
            aborting_ = true;
        }
    } // namespace Detail

    void
    ConcurrencyModel::Thread(std::function<void()> body)
    {
        threads_.push_back({ "", std::move(body) });
    }

    void
    ConcurrencyModel::Thread(std::string name, std::function<void()> body)
    {
        threads_.push_back({ std::move(name), std::move(body) });
    }

    void
    ConcurrencyModel::Invariant(std::function<bool()> predicate,
                                std::string description)
    {
        invariants_.push_back({ std::move(description), std::move(predicate) });
    }

    void
    ConcurrencyModel::Verify(std::function<void()> verifier)
    {
        verifiers_.push_back(std::move(verifier));
    }

    namespace
    {
        [[nodiscard]] bool
        AdvanceDfsTree(std::vector<Detail::DecisionPoint> &tree)
        {
            while (!tree.empty())
            {
                auto &back = tree.back();
                if (back.chosenIndex + 1 < back.runnable.size())
                {
                    ++back.chosenIndex;
                    return true;
                }
                tree.pop_back();
            }
            return false;
        }

        [[nodiscard]] ConcurrencyResult
        RunSingleSchedule(
            const std::function<void(ConcurrencyModel &)> &modelBuilder,
            Detail::SchedulePolicy &policy,
            std::size_t maxSteps,
            std::size_t scheduleNumber,
            std::uint64_t replaySeed)
        {
            ConcurrencyModel model;
            modelBuilder(model);

            ConcurrencyResult out;
            out.schedulesExplored = scheduleNumber;
            out.replaySeed = replaySeed;

            if (model.Threads().empty())
            {
                return out;
            }

            Detail::ConcurrencyRuntime runtime(model.Threads(),
                                               policy,
                                               maxSteps);
            runtime.Run(model.Threads());

            if (runtime.HasDefect())
            {
                out.passed = false;
                out.defect = runtime.Defect();
                out.failingSchedule = scheduleNumber;
                out.failingTrace = runtime.Trace();
                out.message = runtime.DefectMessage();
                return out;
            }

            for (const auto &invariant : model.Invariants())
            {
                bool holds = false;
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
                try
                {
                    holds = invariant.predicate();
                }
                catch (const std::exception &error)
                {
                    out.passed = false;
                    out.defect = ConcurrencyDefectKind::kInvariantViolation;
                    out.failingSchedule = scheduleNumber;
                    out.failingTrace = runtime.Trace();
                    out.message = invariant.description
                                  + " (threw: " + error.what() + ")";
                    return out;
                }
#else
                holds = invariant.predicate();
#endif
                if (!holds)
                {
                    out.passed = false;
                    out.defect = ConcurrencyDefectKind::kInvariantViolation;
                    out.failingSchedule = scheduleNumber;
                    out.failingTrace = runtime.Trace();
                    out.message = invariant.description;
                    return out;
                }
            }

            for (const auto &verifier : model.Verifiers())
            {
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
                try
                {
                    verifier();
                }
                catch (const std::exception &error)
                {
                    out.passed = false;
                    out.defect = ConcurrencyDefectKind::kInvariantViolation;
                    out.failingSchedule = scheduleNumber;
                    out.failingTrace = runtime.Trace();
                    out.message = error.what();
                    return out;
                }
#else
                verifier();
#endif
            }

            return out;
        }
    } // namespace

    ConcurrencyResult
    ExploreInterleavings(
        const std::function<void(ConcurrencyModel &)> &modelBuilder,
        const ConcurrencyOptions &options)
    {
        if (!modelBuilder)
        {
            Detail::ThrowOrAbort(std::invalid_argument(
                "ExploreInterleavings: modelBuilder must not be empty"));
        }
        if (options.maxSchedules == 0)
        {
            Detail::ThrowOrAbort(std::invalid_argument(
                "ExploreInterleavings: maxSchedules must be >= 1"));
        }
        if (options.maxStepsPerSchedule == 0)
        {
            Detail::ThrowOrAbort(std::invalid_argument(
                "ExploreInterleavings: maxStepsPerSchedule must be >= 1"));
        }

        if (options.strategy == ExplorationStrategy::kReplayTrace)
        {
            Detail::ReplaySchedulePolicy policy(options.replayTrace);
            auto result = RunSingleSchedule(modelBuilder,
                                            policy,
                                            options.maxStepsPerSchedule,
                                            1,
                                            options.seed);
            result.exhaustive = false;
            return result;
        }

        if (options.strategy == ExplorationStrategy::kPctRandom)
        {
            ConcurrencyResult summary;
            std::uint64_t rng = options.seed;
            std::size_t estimatedSteps = 16;
            for (std::size_t schedule = 1; schedule <= options.maxSchedules;
                 ++schedule)
            {
                const std::uint64_t scheduleSeed = Detail::SplitMix64Next(rng);
                ConcurrencyModel probeModel;
                modelBuilder(probeModel);
                const std::size_t threadCount = probeModel.Threads().size();
                if (threadCount == 0)
                {
                    summary.schedulesExplored = schedule;
                    summary.exhaustive = true;
                    return summary;
                }

                Detail::PctSchedulePolicy policy(threadCount,
                                                 options.bugDepth,
                                                 estimatedSteps,
                                                 scheduleSeed);
                auto single = RunSingleSchedule(modelBuilder,
                                                policy,
                                                options.maxStepsPerSchedule,
                                                schedule,
                                                scheduleSeed);
                summary.schedulesExplored = schedule;
                if (!single.failingTrace.empty()
                    && single.failingTrace.size() > estimatedSteps)
                {
                    estimatedSteps = single.failingTrace.size();
                }
                if (!single.passed)
                {
                    single.schedulesExplored = schedule;
                    if (options.stopOnFirstDefect)
                    {
                        return single;
                    }
                    if (summary.passed)
                    {
                        summary = std::move(single);
                    }
                }
            }
            return summary;
        }

        std::vector<Detail::DecisionPoint> tree;
        ConcurrencyResult summary;
        for (std::size_t schedule = 1; schedule <= options.maxSchedules;
             ++schedule)
        {
            Detail::DfsSchedulePolicy policy(tree, options.maxPreemptions);
            auto single = RunSingleSchedule(modelBuilder,
                                            policy,
                                            options.maxStepsPerSchedule,
                                            schedule,
                                            options.seed);
            summary.schedulesExplored = schedule;
            if (!single.passed)
            {
                single.schedulesExplored = schedule;
                if (options.stopOnFirstDefect)
                {
                    return single;
                }
                if (summary.passed)
                {
                    summary = std::move(single);
                }
            }
            if (!AdvanceDfsTree(tree))
            {
                summary.exhaustive = true;
                break;
            }
        }
        return summary;
    }

    ConcurrencyResult
    ReplayInterleaving(
        const std::function<void(ConcurrencyModel &)> &modelBuilder,
        const std::vector<std::size_t> &trace,
        std::size_t maxSteps)
    {
        ConcurrencyOptions options;
        options.strategy = ExplorationStrategy::kReplayTrace;
        options.replayTrace = trace;
        options.maxSchedules = 1;
        options.maxStepsPerSchedule = maxSteps;
        return ExploreInterleavings(modelBuilder, options);
    }
} // namespace Canonique::Catch3
