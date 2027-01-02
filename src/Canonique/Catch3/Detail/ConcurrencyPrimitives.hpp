// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace Canonique::Catch3
{
    /// Returns true when called inside a deterministic concurrency model.
    [[nodiscard]] bool
    InConcurrencyModel() noexcept;

    /// Returns the logical 0-based worker thread index inside a concurrency
    /// model, or `std::nullopt` when called outside a model.
    [[nodiscard]] std::optional<std::size_t>
    CurrentLogicalThreadId() noexcept;

    /// Inserts a deterministic scheduling decision point inside a concurrency
    /// model (no-op outside a model).
    void
    YieldPoint(std::string_view label = {});

    namespace Detail
    {
        class ConcurrencyRuntime;

        [[nodiscard]] ConcurrencyRuntime *
        ActiveConcurrencyRuntime() noexcept;

        /// Per-thread logical timestamp vector for happens-before tracking.
        struct VectorClock final
        {
            std::vector<std::uint64_t> clocks;

            void
            EnsureSize(std::size_t count);
            void
            Increment(std::size_t threadId);
            void
            MergeFrom(const VectorClock &other);
            [[nodiscard]] std::uint64_t
            At(std::size_t threadId) const noexcept;
            [[nodiscard]] bool
            HappensBefore(const VectorClock &other) const noexcept;
        };

        void
        AtomicBeforeOp(std::string_view name, std::string_view operation);
        void
        AtomicAfterAcquire(const VectorClock &cellClock);
        void
        AtomicBeforeRelease(VectorClock &cellClock);

        void
        SharedCellRecordRead(std::string_view name,
                             const VectorClock &lastWriteClock,
                             const std::optional<std::size_t> &lastWriteThread,
                             std::vector<std::uint64_t> &readClocks);

        void
        SharedCellRecordWrite(std::string_view name,
                              VectorClock &lastWriteClock,
                              std::optional<std::size_t> &lastWriteThread,
                              std::vector<std::uint64_t> &readClocks);
    } // namespace Detail

    /// Controlled non-recursive mutex with deterministic scheduling,
    /// happens-before vector-clock synchronization, and wait-for-graph
    /// deadlock detection. Falls back to `std::mutex` outside a model.
    class ControlledMutex final
    {
    public:
        explicit ControlledMutex(std::string name = {});
        ~ControlledMutex();

        ControlledMutex(const ControlledMutex &) = delete;
        ControlledMutex &
        operator=(const ControlledMutex &) = delete;
        ControlledMutex(ControlledMutex &&) = delete;
        ControlledMutex &
        operator=(ControlledMutex &&) = delete;

        void
        Lock();
        [[nodiscard]] bool
        TryLock();
        void
        Unlock();

        // Standard BasicLockable / Lockable compatibility for std::scoped_lock
        // and std::unique_lock.
        void
        lock()
        {
            Lock();
        }
        [[nodiscard]] bool
        try_lock()
        {
            return TryLock();
        }
        void
        unlock()
        {
            Unlock();
        }

        [[nodiscard]] const std::string &
        Name() const noexcept
        {
            return name_;
        }

    private:
        friend class ControlledCondVar;

        std::string name_;
        std::mutex fallbackMutex_;
        std::optional<std::size_t> owner_;
        Detail::VectorClock releaseClock_;
        std::uint64_t resourceId_ = 0;
    };

    /// Controlled condition variable paired with
    /// `std::unique_lock<ControlledMutex>`. Falls back to
    /// `std::condition_variable` outside a model.
    class ControlledCondVar final
    {
    public:
        explicit ControlledCondVar(std::string name = {});
        ~ControlledCondVar();

        ControlledCondVar(const ControlledCondVar &) = delete;
        ControlledCondVar &
        operator=(const ControlledCondVar &) = delete;
        ControlledCondVar(ControlledCondVar &&) = delete;
        ControlledCondVar &
        operator=(ControlledCondVar &&) = delete;

        void
        Wait(std::unique_lock<ControlledMutex> &lock);

        template<typename Predicate>
        void
        Wait(std::unique_lock<ControlledMutex> &lock, Predicate &&predicate)
        {
            while (!predicate())
            {
                Wait(lock);
            }
        }

        void
        NotifyOne();
        void
        NotifyAll();

        [[nodiscard]] const std::string &
        Name() const noexcept
        {
            return name_;
        }

    private:
        std::string name_;
        std::condition_variable fallbackCondVar_;
        std::deque<std::size_t> waiters_;
        Detail::VectorClock signalClock_;
        std::uint64_t resourceId_ = 0;
    };

    /// Controlled counting semaphore with happens-before propagation and
    /// deadlock tracking.
    class ControlledSemaphore final
    {
    public:
        explicit ControlledSemaphore(std::size_t initialCount = 0,
                                     std::string name = {});
        ~ControlledSemaphore();

        ControlledSemaphore(const ControlledSemaphore &) = delete;
        ControlledSemaphore &
        operator=(const ControlledSemaphore &) = delete;
        ControlledSemaphore(ControlledSemaphore &&) = delete;
        ControlledSemaphore &
        operator=(ControlledSemaphore &&) = delete;

        void
        Acquire();
        [[nodiscard]] bool
        TryAcquire();
        void
        Release(std::size_t count = 1);

        [[nodiscard]] std::size_t
        Available() const;

    private:
        std::string name_;
        mutable std::mutex fallbackMutex_;
        std::condition_variable fallbackCondVar_;
        std::size_t count_ = 0;
        Detail::VectorClock releaseClock_;
        std::uint64_t resourceId_ = 0;
    };

    /// Controlled reusable N-thread barrier with happens-before propagation
    /// and deadlock detection when fewer than N threads arrive.
    class ControlledBarrier final
    {
    public:
        explicit ControlledBarrier(std::size_t participantCount,
                                   std::string name = {});
        ~ControlledBarrier();

        ControlledBarrier(const ControlledBarrier &) = delete;
        ControlledBarrier &
        operator=(const ControlledBarrier &) = delete;
        ControlledBarrier(ControlledBarrier &&) = delete;
        ControlledBarrier &
        operator=(ControlledBarrier &&) = delete;

        void
        ArriveAndWait();

    private:
        std::string name_;
        std::size_t threshold_ = 0;
        std::size_t arrived_ = 0;
        std::size_t generation_ = 0;
        std::mutex fallbackMutex_;
        std::condition_variable fallbackCondVar_;
        std::vector<std::size_t> waitingThreads_;
        Detail::VectorClock phaseClock_;
        Detail::VectorClock completedClock_;
        std::uint64_t resourceId_ = 0;
    };

    /// Controlled atomic wrapper that inserts deterministic scheduling points
    /// around atomic operations and propagates release/acquire happens-before
    /// edges to `SharedCell<T>`. Falls back to `std::atomic<T>` outside a
    /// model.
    template<typename T>
    class ControlledAtomic final
    {
    public:
        static_assert(std::is_trivially_copyable_v<T>,
                      "ControlledAtomic requires a trivially copyable T");

        explicit ControlledAtomic(T initial = T{}, std::string name = {})
            : name_(std::move(name))
            , value_(initial)
        {}

        ControlledAtomic(const ControlledAtomic &) = delete;
        ControlledAtomic &
        operator=(const ControlledAtomic &) = delete;
        ControlledAtomic(ControlledAtomic &&) = delete;
        ControlledAtomic &
        operator=(ControlledAtomic &&) = delete;

        [[nodiscard]] T
        Load(std::memory_order order = std::memory_order_seq_cst)
        {
            if (Detail::ActiveConcurrencyRuntime() == nullptr)
            {
                return value_.load(order);
            }
            Detail::AtomicBeforeOp(name_, "load");
            T result = value_.load(std::memory_order_relaxed);
            if (order != std::memory_order_relaxed)
            {
                Detail::AtomicAfterAcquire(releaseClock_);
            }
            return result;
        }

        void
        Store(T desired, std::memory_order order = std::memory_order_seq_cst)
        {
            if (Detail::ActiveConcurrencyRuntime() == nullptr)
            {
                value_.store(desired, order);
                return;
            }
            Detail::AtomicBeforeOp(name_, "store");
            if (order != std::memory_order_relaxed)
            {
                Detail::AtomicBeforeRelease(releaseClock_);
            }
            value_.store(desired, std::memory_order_relaxed);
        }

        T
        Exchange(T desired, std::memory_order order = std::memory_order_seq_cst)
        {
            if (Detail::ActiveConcurrencyRuntime() == nullptr)
            {
                return value_.exchange(desired, order);
            }
            Detail::AtomicBeforeOp(name_, "exchange");
            if (order != std::memory_order_relaxed)
            {
                Detail::AtomicAfterAcquire(releaseClock_);
                Detail::AtomicBeforeRelease(releaseClock_);
            }
            return value_.exchange(desired, std::memory_order_relaxed);
        }

        bool
        CompareExchangeStrong(T &expected,
                              T desired,
                              std::memory_order success
                              = std::memory_order_seq_cst,
                              std::memory_order failure
                              = std::memory_order_seq_cst)
        {
            if (Detail::ActiveConcurrencyRuntime() == nullptr)
            {
                return value_.compare_exchange_strong(expected,
                                                      desired,
                                                      success,
                                                      failure);
            }
            Detail::AtomicBeforeOp(name_, "cas");
            const bool exchanged
                = value_.compare_exchange_strong(expected,
                                                 desired,
                                                 std::memory_order_relaxed,
                                                 std::memory_order_relaxed);
            if (exchanged)
            {
                if (success != std::memory_order_relaxed)
                {
                    Detail::AtomicAfterAcquire(releaseClock_);
                    Detail::AtomicBeforeRelease(releaseClock_);
                }
            }
            else if (failure != std::memory_order_relaxed)
            {
                Detail::AtomicAfterAcquire(releaseClock_);
            }
            return exchanged;
        }

        template<typename U = T,
                 typename = std::enable_if_t<std::is_integral_v<U>>>
        U
        FetchAdd(U delta, std::memory_order order = std::memory_order_seq_cst)
        {
            if (Detail::ActiveConcurrencyRuntime() == nullptr)
            {
                return value_.fetch_add(delta, order);
            }
            Detail::AtomicBeforeOp(name_, "fetch_add");
            if (order != std::memory_order_relaxed)
            {
                Detail::AtomicAfterAcquire(releaseClock_);
                Detail::AtomicBeforeRelease(releaseClock_);
            }
            return value_.fetch_add(delta, std::memory_order_relaxed);
        }

        template<typename U = T,
                 typename = std::enable_if_t<std::is_integral_v<U>>>
        U
        FetchSub(U delta, std::memory_order order = std::memory_order_seq_cst)
        {
            if (Detail::ActiveConcurrencyRuntime() == nullptr)
            {
                return value_.fetch_sub(delta, order);
            }
            Detail::AtomicBeforeOp(name_, "fetch_sub");
            if (order != std::memory_order_relaxed)
            {
                Detail::AtomicAfterAcquire(releaseClock_);
                Detail::AtomicBeforeRelease(releaseClock_);
            }
            return value_.fetch_sub(delta, std::memory_order_relaxed);
        }

    private:
        std::string name_;
        std::atomic<T> value_;
        Detail::VectorClock releaseClock_;
    };

    /// Race-tracked shared memory cell. Under a deterministic concurrency
    /// model, tracks happens-before vector clocks for every `Read()` and
    /// `Write()` and reports `ConcurrencyDefectKind::kDataRace` immediately on
    /// any unsynchronized concurrent write-write or read-write pair.
    template<typename T>
    class SharedCell final
    {
    public:
        explicit SharedCell(T initial = T{}, std::string name = {})
            : name_(std::move(name))
            , value_(std::move(initial))
        {}

        [[nodiscard]] T
        Read()
        {
            if (Detail::ActiveConcurrencyRuntime() != nullptr)
            {
                Detail::SharedCellRecordRead(name_,
                                             lastWriteClock_,
                                             lastWriteThread_,
                                             readClocks_);
            }
            return value_;
        }

        void
        Write(T value)
        {
            if (Detail::ActiveConcurrencyRuntime() != nullptr)
            {
                Detail::SharedCellRecordWrite(name_,
                                              lastWriteClock_,
                                              lastWriteThread_,
                                              readClocks_);
            }
            value_ = std::move(value);
        }

        template<typename Fn>
        void
        Modify(Fn &&function)
        {
            if (Detail::ActiveConcurrencyRuntime() != nullptr)
            {
                Detail::SharedCellRecordWrite(name_,
                                              lastWriteClock_,
                                              lastWriteThread_,
                                              readClocks_);
            }
            function(value_);
        }

        /// Direct read intended only for post-schedule invariant inspection
        /// after all worker threads have finished.
        [[nodiscard]] const T &
        Inspect() const noexcept
        {
            return value_;
        }

        [[nodiscard]] const std::string &
        Name() const noexcept
        {
            return name_;
        }

    private:
        std::string name_;
        T value_;
        Detail::VectorClock lastWriteClock_;
        std::optional<std::size_t> lastWriteThread_;
        std::vector<std::uint64_t> readClocks_;
    };

    /// Bounded or unbounded FIFO channel built on `ControlledMutex` and
    /// `ControlledCondVar`, supporting backpressure, closing, and full
    /// happens-before tracking.
    template<typename T>
    class ControlledChannel final
    {
    public:
        explicit ControlledChannel(std::size_t capacity = 0,
                                   const std::string &name = {})
            : capacity_(capacity)
            , mutex_(name.empty() ? "channel.mutex" : name + ".mutex")
            , notEmpty_(name.empty() ? "channel.not_empty"
                                     : name + ".not_empty")
            , notFull_(name.empty() ? "channel.not_full" : name + ".not_full")
        {}

        bool
        Send(T value)
        {
            std::unique_lock<ControlledMutex> lock(mutex_);
            if (capacity_ > 0)
            {
                notFull_.Wait(lock, [this] {
                    return closed_ || queue_.size() < capacity_;
                });
            }
            if (closed_)
            {
                return false;
            }
            queue_.push_back(std::move(value));
            notEmpty_.NotifyOne();
            return true;
        }

        [[nodiscard]] bool
        TrySend(T value)
        {
            std::unique_lock<ControlledMutex> lock(mutex_);
            if (closed_ || (capacity_ > 0 && queue_.size() >= capacity_))
            {
                return false;
            }
            queue_.push_back(std::move(value));
            notEmpty_.NotifyOne();
            return true;
        }

        [[nodiscard]] std::optional<T>
        Receive()
        {
            std::unique_lock<ControlledMutex> lock(mutex_);
            notEmpty_.Wait(lock, [this] {
                return closed_ || !queue_.empty();
            });
            if (queue_.empty())
            {
                return std::nullopt;
            }
            T item = std::move(queue_.front());
            queue_.pop_front();
            if (capacity_ > 0)
            {
                notFull_.NotifyOne();
            }
            return item;
        }

        [[nodiscard]] std::optional<T>
        TryReceive()
        {
            std::unique_lock<ControlledMutex> lock(mutex_);
            if (queue_.empty())
            {
                return std::nullopt;
            }
            T item = std::move(queue_.front());
            queue_.pop_front();
            if (capacity_ > 0)
            {
                notFull_.NotifyOne();
            }
            return item;
        }

        void
        Close()
        {
            std::unique_lock<ControlledMutex> lock(mutex_);
            closed_ = true;
            notEmpty_.NotifyAll();
            notFull_.NotifyAll();
        }

    private:
        std::size_t capacity_ = 0;
        bool closed_ = false;
        std::deque<T> queue_;
        ControlledMutex mutex_;
        ControlledCondVar notEmpty_;
        ControlledCondVar notFull_;
    };
} // namespace Canonique::Catch3
