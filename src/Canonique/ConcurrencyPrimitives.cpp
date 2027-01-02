// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Canonique/Catch3/Detail/ConcurrencyPrimitives.hpp>
#include <Canonique/ConcurrencyRuntime.hpp>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Canonique::Catch3
{
    namespace Detail
    {
        void
        AtomicBeforeOp(std::string_view, std::string_view)
        {
            if (auto *runtime = ActiveConcurrencyRuntime();
                runtime != nullptr
                && ConcurrencyRuntime::tlsThreadId.has_value())
            {
                runtime->YieldFromWorker(*ConcurrencyRuntime::tlsThreadId);
            }
        }

        void
        AtomicAfterAcquire(const VectorClock &cellClock)
        {
            if (auto *runtime = ActiveConcurrencyRuntime();
                runtime != nullptr
                && ConcurrencyRuntime::tlsThreadId.has_value())
            {
                runtime->CurrentClock(*ConcurrencyRuntime::tlsThreadId)
                    .MergeFrom(cellClock);
            }
        }

        void
        AtomicBeforeRelease(VectorClock &cellClock)
        {
            if (auto *runtime = ActiveConcurrencyRuntime();
                runtime != nullptr
                && ConcurrencyRuntime::tlsThreadId.has_value())
            {
                const std::size_t threadId = *ConcurrencyRuntime::tlsThreadId;
                auto &threadClock = runtime->CurrentClock(threadId);
                threadClock.Increment(threadId);
                cellClock.MergeFrom(threadClock);
            }
        }

        void
        SharedCellRecordRead(std::string_view name,
                             const VectorClock &lastWriteClock,
                             const std::optional<std::size_t> &lastWriteThread,
                             std::vector<std::uint64_t> &readClocks)
        {
            auto *runtime = ActiveConcurrencyRuntime();
            if (runtime == nullptr
                || !ConcurrencyRuntime::tlsThreadId.has_value())
            {
                return;
            }
            const std::size_t threadId = *ConcurrencyRuntime::tlsThreadId;
            runtime->YieldFromWorker(threadId);
            auto &myClock = runtime->CurrentClock(threadId);
            myClock.Increment(threadId);

            if (lastWriteThread.has_value() && *lastWriteThread != threadId
                && !lastWriteClock.HappensBefore(myClock))
            {
                std::ostringstream out;
                out << "read-write data race on '"
                    << (name.empty() ? "SharedCell" : std::string(name))
                    << "': " << runtime->ThreadLabel(threadId)
                    << " reads concurrently with write by "
                    << runtime->ThreadLabel(*lastWriteThread);
                runtime->FailSchedule(ConcurrencyDefectKind::kDataRace,
                                      out.str());
            }

            if (readClocks.size() <= threadId)
            {
                readClocks.resize(threadId + 1, 0);
            }
            readClocks[threadId] = myClock.At(threadId);
        }

        void
        SharedCellRecordWrite(std::string_view name,
                              VectorClock &lastWriteClock,
                              std::optional<std::size_t> &lastWriteThread,
                              std::vector<std::uint64_t> &readClocks)
        {
            auto *runtime = ActiveConcurrencyRuntime();
            if (runtime == nullptr
                || !ConcurrencyRuntime::tlsThreadId.has_value())
            {
                return;
            }
            const std::size_t threadId = *ConcurrencyRuntime::tlsThreadId;
            runtime->YieldFromWorker(threadId);
            auto &myClock = runtime->CurrentClock(threadId);
            myClock.Increment(threadId);

            if (lastWriteThread.has_value() && *lastWriteThread != threadId
                && !lastWriteClock.HappensBefore(myClock))
            {
                std::ostringstream out;
                out << "write-write data race on '"
                    << (name.empty() ? "SharedCell" : std::string(name))
                    << "': " << runtime->ThreadLabel(threadId)
                    << " writes concurrently with write by "
                    << runtime->ThreadLabel(*lastWriteThread);
                runtime->FailSchedule(ConcurrencyDefectKind::kDataRace,
                                      out.str());
            }

            for (std::size_t reader = 0; reader < readClocks.size(); ++reader)
            {
                if (reader != threadId
                    && readClocks[reader] > myClock.At(reader))
                {
                    std::ostringstream out;
                    out << "write-read data race on '"
                        << (name.empty() ? "SharedCell" : std::string(name))
                        << "': " << runtime->ThreadLabel(threadId)
                        << " writes concurrently with read by "
                        << runtime->ThreadLabel(reader);
                    runtime->FailSchedule(ConcurrencyDefectKind::kDataRace,
                                          out.str());
                }
            }

            lastWriteClock = myClock;
            lastWriteThread = threadId;
            readClocks.clear();
        }
    } // namespace Detail

    bool
    InConcurrencyModel() noexcept
    {
        return Detail::ActiveConcurrencyRuntime() != nullptr;
    }

    std::optional<std::size_t>
    CurrentLogicalThreadId() noexcept
    {
        return Detail::ConcurrencyRuntime::tlsThreadId;
    }

    void
    YieldPoint(std::string_view)
    {
        if (auto *runtime = Detail::ActiveConcurrencyRuntime();
            runtime != nullptr
            && Detail::ConcurrencyRuntime::tlsThreadId.has_value())
        {
            runtime->YieldFromWorker(*Detail::ConcurrencyRuntime::tlsThreadId);
        }
    }

    ControlledMutex::ControlledMutex(std::string name)
        : name_(std::move(name))
    {
        if (auto *runtime = Detail::ActiveConcurrencyRuntime();
            runtime != nullptr)
        {
            resourceId_ = runtime->AllocateResourceId();
        }
    }

    ControlledMutex::~ControlledMutex() = default;

    void
    ControlledMutex::Lock()
    {
        auto *runtime = Detail::ActiveConcurrencyRuntime();
        if (runtime == nullptr
            || !Detail::ConcurrencyRuntime::tlsThreadId.has_value())
        {
            fallbackMutex_.lock();
            return;
        }
        if (resourceId_ == 0)
        {
            resourceId_ = runtime->AllocateResourceId();
        }
        const std::size_t threadId = *Detail::ConcurrencyRuntime::tlsThreadId;
        runtime->YieldFromWorker(threadId);

        while (owner_.has_value())
        {
            if (*owner_ == threadId)
            {
                runtime->FailSchedule(
                    ConcurrencyDefectKind::kDeadlock,
                    runtime->ThreadLabel(threadId)
                        + " attempted recursive lock on "
                        + (name_.empty() ? "ControlledMutex" : name_));
            }
            runtime->BlockWorker(threadId,
                                 Detail::WaitKind::kMutex,
                                 resourceId_,
                                 name_.empty() ? "ControlledMutex" : name_,
                                 owner_);
        }

        owner_ = threadId;
        runtime->RecordMutexOwner(resourceId_, threadId);
        auto &threadClock = runtime->CurrentClock(threadId);
        threadClock.MergeFrom(releaseClock_);
        threadClock.Increment(threadId);
    }

    bool
    ControlledMutex::TryLock()
    {
        auto *runtime = Detail::ActiveConcurrencyRuntime();
        if (runtime == nullptr
            || !Detail::ConcurrencyRuntime::tlsThreadId.has_value())
        {
            return fallbackMutex_.try_lock();
        }
        if (resourceId_ == 0)
        {
            resourceId_ = runtime->AllocateResourceId();
        }
        const std::size_t threadId = *Detail::ConcurrencyRuntime::tlsThreadId;
        runtime->YieldFromWorker(threadId);
        if (owner_.has_value())
        {
            return false;
        }
        owner_ = threadId;
        runtime->RecordMutexOwner(resourceId_, threadId);
        auto &threadClock = runtime->CurrentClock(threadId);
        threadClock.MergeFrom(releaseClock_);
        threadClock.Increment(threadId);
        return true;
    }

    void
    ControlledMutex::Unlock()
    {
        auto *runtime = Detail::ActiveConcurrencyRuntime();
        if (runtime == nullptr
            || !Detail::ConcurrencyRuntime::tlsThreadId.has_value())
        {
            fallbackMutex_.unlock();
            return;
        }
        const std::size_t threadId = *Detail::ConcurrencyRuntime::tlsThreadId;
        if (runtime->IsAborting())
        {
            if (owner_.has_value() && *owner_ == threadId)
            {
                owner_.reset();
                runtime->RecordMutexOwner(resourceId_, std::nullopt);
            }
            return;
        }
        if (!owner_.has_value() || *owner_ != threadId)
        {
            runtime->FailSchedule(
                ConcurrencyDefectKind::kLockMisuse,
                runtime->ThreadLabel(threadId) + " unlocked "
                    + (name_.empty() ? "ControlledMutex" : name_)
                    + " without owning it");
        }
        auto &threadClock = runtime->CurrentClock(threadId);
        threadClock.Increment(threadId);
        releaseClock_.MergeFrom(threadClock);
        owner_.reset();
        runtime->RecordMutexOwner(resourceId_, std::nullopt);
        runtime->UnblockResourceWaiters(Detail::WaitKind::kMutex,
                                        resourceId_,
                                        std::nullopt);
    }

    ControlledCondVar::ControlledCondVar(std::string name)
        : name_(std::move(name))
    {
        if (auto *runtime = Detail::ActiveConcurrencyRuntime();
            runtime != nullptr)
        {
            resourceId_ = runtime->AllocateResourceId();
        }
    }

    ControlledCondVar::~ControlledCondVar() = default;

    void
    ControlledCondVar::Wait(std::unique_lock<ControlledMutex> &lock)
    {
        auto *runtime = Detail::ActiveConcurrencyRuntime();
        if (runtime == nullptr
            || !Detail::ConcurrencyRuntime::tlsThreadId.has_value())
        {
            std::unique_lock<std::mutex> rawLock(lock.mutex()->fallbackMutex_,
                                                 std::adopt_lock);
            fallbackCondVar_.wait(rawLock);
            rawLock.release();
            return;
        }
        if (resourceId_ == 0)
        {
            resourceId_ = runtime->AllocateResourceId();
        }
        if (!lock.owns_lock() || lock.mutex() == nullptr)
        {
            runtime->FailSchedule(
                ConcurrencyDefectKind::kLockMisuse,
                "ControlledCondVar::Wait called without holding its "
                "ControlledMutex");
        }
        const std::size_t threadId = *Detail::ConcurrencyRuntime::tlsThreadId;
        waiters_.push_back(threadId);
        lock.unlock();
        runtime->BlockWorker(threadId,
                             Detail::WaitKind::kCondVar,
                             resourceId_,
                             name_.empty() ? "ControlledCondVar" : name_,
                             std::nullopt);
        runtime->CurrentClock(threadId).MergeFrom(signalClock_);
        lock.lock();
    }

    void
    ControlledCondVar::NotifyOne()
    {
        auto *runtime = Detail::ActiveConcurrencyRuntime();
        if (runtime == nullptr
            || !Detail::ConcurrencyRuntime::tlsThreadId.has_value())
        {
            fallbackCondVar_.notify_one();
            return;
        }
        if (resourceId_ == 0)
        {
            resourceId_ = runtime->AllocateResourceId();
        }
        const std::size_t threadId = *Detail::ConcurrencyRuntime::tlsThreadId;
        auto &threadClock = runtime->CurrentClock(threadId);
        threadClock.Increment(threadId);
        signalClock_.MergeFrom(threadClock);
        if (!waiters_.empty())
        {
            const std::size_t target = waiters_.front();
            waiters_.pop_front();
            runtime->UnblockResourceWaiters(Detail::WaitKind::kCondVar,
                                            resourceId_,
                                            target);
        }
    }

    void
    ControlledCondVar::NotifyAll()
    {
        auto *runtime = Detail::ActiveConcurrencyRuntime();
        if (runtime == nullptr
            || !Detail::ConcurrencyRuntime::tlsThreadId.has_value())
        {
            fallbackCondVar_.notify_all();
            return;
        }
        if (resourceId_ == 0)
        {
            resourceId_ = runtime->AllocateResourceId();
        }
        const std::size_t threadId = *Detail::ConcurrencyRuntime::tlsThreadId;
        auto &threadClock = runtime->CurrentClock(threadId);
        threadClock.Increment(threadId);
        signalClock_.MergeFrom(threadClock);
        waiters_.clear();
        runtime->UnblockResourceWaiters(Detail::WaitKind::kCondVar,
                                        resourceId_,
                                        std::nullopt);
    }

    ControlledSemaphore::ControlledSemaphore(std::size_t initialCount,
                                             std::string name)
        : name_(std::move(name))
        , count_(initialCount)
    {
        if (auto *runtime = Detail::ActiveConcurrencyRuntime();
            runtime != nullptr)
        {
            resourceId_ = runtime->AllocateResourceId();
        }
    }

    ControlledSemaphore::~ControlledSemaphore() = default;

    void
    ControlledSemaphore::Acquire()
    {
        auto *runtime = Detail::ActiveConcurrencyRuntime();
        if (runtime == nullptr
            || !Detail::ConcurrencyRuntime::tlsThreadId.has_value())
        {
            std::unique_lock<std::mutex> lock(fallbackMutex_);
            fallbackCondVar_.wait(lock, [this] {
                return count_ > 0;
            });
            --count_;
            return;
        }
        if (resourceId_ == 0)
        {
            resourceId_ = runtime->AllocateResourceId();
        }
        const std::size_t threadId = *Detail::ConcurrencyRuntime::tlsThreadId;
        runtime->YieldFromWorker(threadId);
        while (count_ == 0)
        {
            runtime->BlockWorker(threadId,
                                 Detail::WaitKind::kSemaphore,
                                 resourceId_,
                                 name_.empty() ? "ControlledSemaphore" : name_,
                                 std::nullopt);
        }
        --count_;
        auto &threadClock = runtime->CurrentClock(threadId);
        threadClock.MergeFrom(releaseClock_);
        threadClock.Increment(threadId);
    }

    bool
    ControlledSemaphore::TryAcquire()
    {
        auto *runtime = Detail::ActiveConcurrencyRuntime();
        if (runtime == nullptr
            || !Detail::ConcurrencyRuntime::tlsThreadId.has_value())
        {
            std::scoped_lock<std::mutex> lock(fallbackMutex_);
            if (count_ == 0)
            {
                return false;
            }
            --count_;
            return true;
        }
        const std::size_t threadId = *Detail::ConcurrencyRuntime::tlsThreadId;
        runtime->YieldFromWorker(threadId);
        if (count_ == 0)
        {
            return false;
        }
        --count_;
        auto &threadClock = runtime->CurrentClock(threadId);
        threadClock.MergeFrom(releaseClock_);
        threadClock.Increment(threadId);
        return true;
    }

    void
    ControlledSemaphore::Release(std::size_t count)
    {
        if (count == 0)
        {
            return;
        }
        auto *runtime = Detail::ActiveConcurrencyRuntime();
        if (runtime == nullptr
            || !Detail::ConcurrencyRuntime::tlsThreadId.has_value())
        {
            {
                std::scoped_lock<std::mutex> lock(fallbackMutex_);
                count_ += count;
            }
            if (count == 1)
            {
                fallbackCondVar_.notify_one();
            }
            else
            {
                fallbackCondVar_.notify_all();
            }
            return;
        }
        if (resourceId_ == 0)
        {
            resourceId_ = runtime->AllocateResourceId();
        }
        const std::size_t threadId = *Detail::ConcurrencyRuntime::tlsThreadId;
        auto &threadClock = runtime->CurrentClock(threadId);
        threadClock.Increment(threadId);
        releaseClock_.MergeFrom(threadClock);
        count_ += count;
        runtime->UnblockResourceWaiters(Detail::WaitKind::kSemaphore,
                                        resourceId_,
                                        std::nullopt);
    }

    std::size_t
    ControlledSemaphore::Available() const
    {
        if (Detail::ActiveConcurrencyRuntime() != nullptr)
        {
            return count_;
        }
        std::scoped_lock<std::mutex> lock(fallbackMutex_);
        return count_;
    }

    ControlledBarrier::ControlledBarrier(std::size_t participantCount,
                                         std::string name)
        : name_(std::move(name))
        , threshold_(participantCount)
    {
        if (participantCount == 0)
        {
            Detail::ThrowOrAbort(std::invalid_argument(
                "ControlledBarrier requires participantCount >= 1"));
        }
        if (auto *runtime = Detail::ActiveConcurrencyRuntime();
            runtime != nullptr)
        {
            resourceId_ = runtime->AllocateResourceId();
        }
    }

    ControlledBarrier::~ControlledBarrier() = default;

    void
    ControlledBarrier::ArriveAndWait()
    {
        auto *runtime = Detail::ActiveConcurrencyRuntime();
        if (runtime == nullptr
            || !Detail::ConcurrencyRuntime::tlsThreadId.has_value())
        {
            std::unique_lock<std::mutex> lock(fallbackMutex_);
            const std::size_t myGeneration = generation_;
            ++arrived_;
            if (arrived_ >= threshold_)
            {
                arrived_ = 0;
                ++generation_;
                fallbackCondVar_.notify_all();
            }
            else
            {
                fallbackCondVar_.wait(lock, [this, myGeneration] {
                    return generation_ != myGeneration;
                });
            }
            return;
        }
        if (resourceId_ == 0)
        {
            resourceId_ = runtime->AllocateResourceId();
        }
        const std::size_t threadId = *Detail::ConcurrencyRuntime::tlsThreadId;
        runtime->YieldFromWorker(threadId);

        auto &threadClock = runtime->CurrentClock(threadId);
        threadClock.Increment(threadId);
        phaseClock_.MergeFrom(threadClock);
        ++arrived_;
        const std::size_t myGeneration = generation_;

        if (arrived_ >= threshold_)
        {
            arrived_ = 0;
            ++generation_;
            completedClock_ = phaseClock_;
            phaseClock_.clocks.clear();
            threadClock.MergeFrom(completedClock_);
            waitingThreads_.clear();
            runtime->UnblockResourceWaiters(Detail::WaitKind::kBarrier,
                                            resourceId_,
                                            std::nullopt);
            return;
        }

        waitingThreads_.push_back(threadId);
        // The last arriving worker increments generation_ while BlockWorker
        // suspends this worker.
        // cppcheck-suppress knownConditionTrueFalse
        while (generation_ == myGeneration)
        {
            runtime->BlockWorker(threadId,
                                 Detail::WaitKind::kBarrier,
                                 resourceId_,
                                 name_.empty() ? "ControlledBarrier" : name_,
                                 std::nullopt);
        }
        runtime->CurrentClock(threadId).MergeFrom(completedClock_);
    }
} // namespace Canonique::Catch3
