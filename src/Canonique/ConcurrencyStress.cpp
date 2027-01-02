// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Canonique/Catch3/Concurrency.hpp>
#include <Canonique/ConcurrencyRuntime.hpp>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace Canonique::Catch3
{
    StressResult
    RunConcurrencyStress(
        const std::function<void(std::size_t iteration,
                                 std::size_t threadIndex,
                                 std::uint64_t seed)> &worker,
        const std::function<bool(std::size_t iteration)> &invariant,
        const StressOptions &options)
    {
        if (!worker)
        {
            Detail::ThrowOrAbort(std::invalid_argument(
                "RunConcurrencyStress: worker must not be empty"));
        }
        if (options.threads == 0)
        {
            Detail::ThrowOrAbort(std::invalid_argument(
                "RunConcurrencyStress: threads must be >= 1"));
        }

        std::size_t iterations = options.iterations;
        if (IsThreadSanitizerActive() && options.maxIterationsUnderTsan > 0
            && iterations > options.maxIterationsUnderTsan)
        {
            iterations = options.maxIterationsUnderTsan;
        }

        StressResult result;
        const auto startTime = std::chrono::steady_clock::now();
        const auto deadline = startTime + options.timeout;
        std::uint64_t rng = options.seed;

        for (std::size_t iteration = 0; iteration < iterations; ++iteration)
        {
            if (options.timeout.count() > 0
                && std::chrono::steady_clock::now() >= deadline)
            {
                result.passed = false;
                result.timedOut = true;
                result.failedIteration = iteration;
                result.failureMessage = "concurrency stress timed out";
                break;
            }

            std::mutex barrierMutex;
            std::condition_variable barrierCondVar;
            std::size_t arrived = 0;
            bool startReleased = false;

#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
            std::mutex errorMutex;
#endif
            std::string firstError;

            std::vector<std::uint64_t> seeds(options.threads);
            for (std::size_t threadIndex = 0; threadIndex < options.threads;
                 ++threadIndex)
            {
                seeds[threadIndex] = Detail::SplitMix64Next(rng);
            }

            std::vector<std::thread> threads;
            threads.reserve(options.threads);
            for (std::size_t threadIndex = 0; threadIndex < options.threads;
                 ++threadIndex)
            {
                threads.emplace_back([&, iteration, threadIndex] {
                    {
                        std::unique_lock<std::mutex> lock(barrierMutex);
                        ++arrived;
                        if (arrived == options.threads)
                        {
                            startReleased = true;
                            barrierCondVar.notify_all();
                        }
                        else
                        {
                            barrierCondVar.wait(lock, [&startReleased] {
                                return startReleased;
                            });
                        }
                    }
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
                    try
                    {
                        worker(iteration, threadIndex, seeds[threadIndex]);
                    }
                    catch (const std::exception &error)
                    {
                        std::scoped_lock<std::mutex> lock(errorMutex);
                        if (firstError.empty())
                        {
                            firstError = error.what();
                        }
                    }
                    catch (...)
                    {
                        std::scoped_lock<std::mutex> lock(errorMutex);
                        if (firstError.empty())
                        {
                            firstError = "unknown worker exception";
                        }
                    }
#else
                    worker(iteration, threadIndex, seeds[threadIndex]);
#endif
                });
            }

            for (auto &workerThread : threads)
            {
                if (workerThread.joinable())
                {
                    workerThread.join();
                }
            }

            result.iterationsRun = iteration + 1;

            if (!firstError.empty())
            {
                result.passed = false;
                result.failedIteration = iteration;
                result.failureMessage = firstError;
                if (options.stopOnFirstFailure)
                {
                    break;
                }
            }
            else if (invariant)
            {
                bool holds = false;
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
                try
                {
                    holds = invariant(iteration);
                }
                catch (const std::exception &error)
                {
                    result.passed = false;
                    result.failedIteration = iteration;
                    result.failureMessage
                        = std::string("invariant threw: ") + error.what();
                    if (options.stopOnFirstFailure)
                    {
                        break;
                    }
                    continue;
                }
#else
                holds = invariant(iteration);
#endif
                if (!holds)
                {
                    result.passed = false;
                    result.failedIteration = iteration;
                    result.failureMessage
                        = "stress invariant failed on iteration "
                          + std::to_string(iteration);
                    if (options.stopOnFirstFailure)
                    {
                        break;
                    }
                }
            }
        }

        result.elapsed = std::chrono::steady_clock::now() - startTime;
        return result;
    }
} // namespace Canonique::Catch3
