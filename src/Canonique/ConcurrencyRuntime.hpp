// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Canonique/Catch3/Concurrency.hpp>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace Canonique::Catch3::Detail
{
    [[nodiscard]] inline std::uint64_t
    SplitMix64Next(std::uint64_t &state) noexcept
    {
        state += 0x9E3779B97F4A7C15ULL;
        std::uint64_t mixed = state;
        mixed = (mixed ^ (mixed >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        mixed = (mixed ^ (mixed >> 27U)) * 0x94D049BB133111EBULL;
        return mixed ^ (mixed >> 31U);
    }

    [[nodiscard]] inline std::size_t
    UniformIndex(std::uint64_t &state, std::size_t bound) noexcept
    {
        if (bound <= 1)
        {
            return 0;
        }
        return static_cast<std::size_t>(SplitMix64Next(state) % bound);
    }

    struct AbortScheduleException final: std::exception
    {
        AbortScheduleException() = default;
        AbortScheduleException(const AbortScheduleException &) = default;
        AbortScheduleException(AbortScheduleException &&) noexcept = default;
        AbortScheduleException &
        operator=(const AbortScheduleException &) = default;
        AbortScheduleException &
        operator=(AbortScheduleException &&) noexcept = default;
        ~AbortScheduleException() override;

        [[nodiscard]] const char *
        what() const noexcept override;
    };

    template<typename Exception>
    [[noreturn]] void
    ThrowOrAbort(const Exception &exception)
    {
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
        throw exception;
#else
        std::fputs(exception.what(), stderr);
        std::fputc('\n', stderr);
        std::abort();
#endif
    }

    enum class ThreadStatus : std::uint8_t
    {
        kRunnable = 0,
        kBlocked = 1,
        kFinished = 2,
    };

    enum class WaitKind : std::uint8_t
    {
        kNone = 0,
        kMutex = 1,
        kCondVar = 2,
        kSemaphore = 3,
        kBarrier = 4,
    };

    struct DecisionPoint final
    {
        std::vector<std::size_t> runnable;
        std::size_t chosenIndex = 0;
        std::size_t preemptionsBefore = 0;
        std::optional<std::size_t> lastThreadBefore;
    };

    class SchedulePolicy
    {
    public:
        virtual ~SchedulePolicy();

        [[nodiscard]] virtual std::size_t
        ChooseNext(const std::vector<std::size_t> &runnable,
                   std::optional<std::size_t> lastThread,
                   std::size_t stepIndex) = 0;
    };

    class ConcurrencyRuntime final
    {
    public:
        struct ThreadSlot final
        {
            std::string name;
            ThreadStatus status = ThreadStatus::kRunnable;
            WaitKind waitingKind = WaitKind::kNone;
            std::uint64_t waitingResource = 0;
            std::string waitingResourceName;
            std::optional<std::size_t> waitingOnOwner;
            VectorClock clock;
            std::condition_variable turnCondVar;
            bool myTurn = false;
        };

        ConcurrencyRuntime(
            const std::vector<ConcurrencyModel::ThreadSpec> &specs,
            SchedulePolicy &policy,
            std::size_t maxSteps);

        [[nodiscard]] std::uint64_t
        AllocateResourceId();

        [[nodiscard]] std::size_t
        ThreadCount() const noexcept;

        [[nodiscard]] std::string
        ThreadLabel(std::size_t threadId) const;

        [[nodiscard]] VectorClock &
        CurrentClock(std::size_t threadId);

        [[nodiscard]] bool
        HasDefect() const noexcept;

        [[nodiscard]] ConcurrencyDefectKind
        Defect() const noexcept;

        [[nodiscard]] const std::string &
        DefectMessage() const noexcept;

        [[nodiscard]] const std::vector<std::size_t> &
        Trace() const noexcept;

        [[nodiscard]] bool
        IsAborting() const;

        void
        Run(const std::vector<ConcurrencyModel::ThreadSpec> &specs);

        void
        YieldFromWorker(std::size_t threadId);

        void
        BlockWorker(std::size_t threadId,
                    WaitKind kind,
                    std::uint64_t resourceId,
                    std::string resourceName,
                    std::optional<std::size_t> owner);

        void
        UnblockResourceWaiters(WaitKind kind,
                               std::uint64_t resourceId,
                               std::optional<std::size_t> specificThread);

        [[noreturn]] void
        FailSchedule(ConcurrencyDefectKind kind, std::string message);

        void
        RecordMutexOwner(std::uint64_t resourceId,
                         std::optional<std::size_t> owner);

        [[nodiscard]] std::optional<std::size_t>
        MutexOwner(std::uint64_t resourceId) const;

        static thread_local ConcurrencyRuntime *tlsRuntime;
        static thread_local std::optional<std::size_t> tlsThreadId;

    private:
        void
        WorkerEntry(std::size_t threadId, const std::function<void()> &body);

        [[nodiscard]] std::optional<std::string>
        FindWaitForCycleLocked(std::size_t startThreadId) const;

        void
        RecordDeadlockLocked();

        SchedulePolicy &policy_;
        std::size_t maxSteps_ = 0;
        mutable std::mutex schedulerMutex_;
        std::condition_variable readyCondVar_;
        std::condition_variable schedulerCondVar_;
        std::vector<std::unique_ptr<ThreadSlot>> slots_;
        std::map<std::uint64_t, std::size_t> mutexOwners_;
        std::size_t registeredCount_ = 0;
        std::size_t stepCount_ = 0;
        std::optional<std::size_t> activeThread_;
        std::optional<std::size_t> lastChosen_;
        std::vector<std::size_t> trace_;
        std::uint64_t nextResourceId_ = 0;
        ConcurrencyDefectKind defect_ = ConcurrencyDefectKind::kNone;
        std::string defectMessage_;
        bool aborting_ = false;
    };
} // namespace Canonique::Catch3::Detail
