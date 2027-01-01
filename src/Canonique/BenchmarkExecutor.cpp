// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// The contention engine: the threads of one cell, which stay for all its
// epochs. Each epoch every thread is at the barrier exactly once, whether its
// body measured, returned early or threw, so that no thread waits for ever.

#include <Progmasoft/Catch3/Internal/CompilerCapabilities.hpp>
#include <Progmasoft/Catch3/Internal/Enforce.hpp>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "BenchmarkEngine.hpp"

namespace Canonique::Catch3::Detail
{
    struct BenchExecutor::Pool final
    {
        explicit Pool(std::size_t count)
            : barrier(count)
            , finish(count)
            , failures(count)
        {}

        Pool(const Pool &) = delete;
        Pool(Pool &&) = delete;
        Pool &
        operator=(const Pool &) = delete;
        Pool &
        operator=(Pool &&) = delete;

        /// The threads are told to end and are waited for.
        ~Pool()
        {
            {
                const std::scoped_lock lock(mutex);
                stop = true;
            }
            wake.notify_all();
            for (auto &thread : threads)
            {
                thread.join();
            }
        }

        std::mutex mutex;
        std::condition_variable wake;
        std::condition_variable finished;
        /// The number of the epoch asked for.
        std::uint64_t epoch = 0;
        std::size_t done = 0;
        bool stop = false;
        BenchRunnable *body = nullptr;
        BenchBarrier barrier;
        BenchFinish finish;
        std::atomic<bool> abandoned{ false };
        std::vector<std::exception_ptr> failures;
        std::vector<std::thread> threads;
    };

    BenchExecutor::BenchExecutor(BenchSystem &system,
                                 const BenchContext &pattern,
                                 std::optional<std::size_t> threads,
                                 bool counters)
        : system_(&system)
        , pattern_(pattern)
        , wantsCounters_(counters)
        , contexts_(threads.value_or(1))
        , counters_(contexts_.size())
    {
        pattern_.threadCount = contexts_.size();
        if (!threads)
        {
            return;
        }
        pool_ = std::make_unique<Pool>(contexts_.size());
        pattern_.barrier = &pool_->barrier;
        pattern_.finish = &pool_->finish;
        pattern_.abandoned = &pool_->abandoned;
        Pool &pool = *pool_;
        pool.threads.reserve(contexts_.size());
        // When a thread cannot be made, the destructor of the pool ends those
        // that were: pool_ is a complete member by now.
        for (std::size_t index = 0; index < contexts_.size(); ++index)
        {
            pool.threads.emplace_back([this, &pool, index] {
                Serve(pool, index);
            });
        }
    }

    // pool_ is the last member, so its threads end while the others live.
    BenchExecutor::~BenchExecutor() = default;

    void
    BenchExecutor::RunOne(BenchContext &context,
                          BenchRunnable &body,
                          std::size_t index)
    {
        if (wantsCounters_ && !counters_[index])
        {
            // On the thread that will be counted.
            counters_[index] = system_->OpenCounters();
        }
        context.counters = counters_[index].get();
        BenchMeter meter(context);
        body.Run(meter);
    }

    void
    BenchExecutor::Serve(Pool &pool, std::size_t index) noexcept
    {
        std::uint64_t served = 0;
        for (;;)
        {
            BenchRunnable *body = nullptr;
            {
                std::unique_lock<std::mutex> lock(pool.mutex);
                pool.wake.wait(lock, [&pool, served] {
                    return pool.stop || pool.epoch != served;
                });
                if (pool.stop)
                {
                    return;
                }
                served = pool.epoch;
                body = pool.body;
            }
            BenchContext &context = contexts_[index];
            CATCH_TRY
            {
                RunOne(context, *body, index);
            }
            CATCH_CATCH_ALL
            {
                pool.failures[index] = std::current_exception();
                if (!context.arrived)
                {
                    pool.abandoned.store(true, std::memory_order_release);
                }
            }
            // Every thread is at both once in each epoch, whatever its body
            // did.
            if (!context.arrived)
            {
                pool.barrier.Wait();
            }
            if (!context.finished)
            {
                pool.finish.Wait();
            }
            {
                const std::scoped_lock lock(pool.mutex);
                ++pool.done;
            }
            pool.finished.notify_one();
        }
    }

    const std::vector<BenchContext> &
    BenchExecutor::Run(BenchRunnable &body, std::uint64_t iterations)
    {
        for (std::size_t index = 0; index < contexts_.size(); ++index)
        {
            contexts_[index] = pattern_;
            contexts_[index].iterations = iterations;
            contexts_[index].threadIndex = index;
        }
        if (pool_)
        {
            pool_->abandoned.store(false, std::memory_order_relaxed);
            for (auto &failure : pool_->failures)
            {
                failure = nullptr;
            }
            {
                const std::scoped_lock lock(pool_->mutex);
                pool_->body = &body;
                pool_->done = 0;
                ++pool_->epoch;
            }
            pool_->wake.notify_all();
            {
                std::unique_lock<std::mutex> lock(pool_->mutex);
                pool_->finished.wait(lock, [this] {
                    return pool_->done == contexts_.size();
                });
            }
            for (const auto &failure : pool_->failures)
            {
                if (failure)
                {
                    std::rethrow_exception(failure);
                }
            }
        }
        else
        {
            RunOne(contexts_.front(), body, 0);
        }
        for (const auto &context : contexts_)
        {
            if (!context.epoch.measured)
            {
                Catch::throw_logic_error(
                    "a benchmark body returned without a completed "
                    "measurement; it has to call meter.measure()");
            }
        }
        return contexts_;
    }
} // namespace Canonique::Catch3::Detail
