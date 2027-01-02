// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Canonique/Catch3/Async.hpp>
#include <algorithm>
#include <chrono>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace Canonique::Catch3
{
    AsyncTimeoutError::AsyncTimeoutError(AsyncClock::duration elapsed,
                                         AsyncClock::duration timeout,
                                         std::size_t pendingTimers,
                                         const std::string &detail)
        : std::runtime_error(Detail::BuildTimeoutMessage(elapsed,
                                                         timeout,
                                                         pendingTimers,
                                                         detail))
        , elapsed_(elapsed)
        , timeout_(timeout)
        , pendingTimers_(pendingTimers)
    {}

    AsyncTimeoutError::~AsyncTimeoutError() = default;

    AsyncCancelledError::AsyncCancelledError(const std::string &message)
        : std::runtime_error(message)
    {}

    AsyncCancelledError::~AsyncCancelledError() = default;

    namespace Detail
    {
        std::string
        FormatVirtualDuration(AsyncClock::duration span)
        {
            const auto nanoseconds
                = std::chrono::duration_cast<std::chrono::nanoseconds>(span)
                      .count();
            std::ostringstream out;
            if (nanoseconds == 0)
            {
                return "0ns";
            }
            if (nanoseconds % 1000000000LL == 0)
            {
                out << (nanoseconds / 1000000000LL) << "s";
            }
            else if (nanoseconds % 1000000LL == 0)
            {
                out << (nanoseconds / 1000000LL) << "ms";
            }
            else if (nanoseconds % 1000LL == 0)
            {
                out << (nanoseconds / 1000LL) << "us";
            }
            else
            {
                out << nanoseconds << "nanoseconds";
            }
            return out.str();
        }

        std::string
        BuildTimeoutMessage(AsyncClock::duration elapsed,
                            AsyncClock::duration timeout,
                            std::size_t pendingTimers,
                            const std::string &detail)
        {
            std::ostringstream out;
            out << "Async operation timed out after "
                << FormatVirtualDuration(elapsed)
                << " of virtual time (limit: " << FormatVirtualDuration(timeout)
                << ", pending timers: " << pendingTimers << ")";
            if (!detail.empty())
            {
                out << ": " << detail;
            }
            return out.str();
        }

        void
        ValidateWaitOptions(const AsyncWaitOptions &options)
        {
            if (options.timeout < AsyncClock::duration::zero())
            {
                Detail::ThrowOrAbort(std::invalid_argument(
                    "AsyncWaitOptions::timeout must not be negative"));
            }
            if (options.step.has_value()
                && *options.step <= AsyncClock::duration::zero())
            {
                Detail::ThrowOrAbort(std::invalid_argument(
                    "AsyncWaitOptions::step must be positive"));
            }
            if (options.maxSteps == 0)
            {
                Detail::ThrowOrAbort(std::invalid_argument(
                    "AsyncWaitOptions::maxSteps must be positive"));
            }
            if (options.realTimeout < std::chrono::milliseconds::zero())
            {
                Detail::ThrowOrAbort(std::invalid_argument(
                    "AsyncWaitOptions::realTimeout must not be negative"));
            }
            if (options.realPollInterval <= std::chrono::microseconds::zero())
            {
                Detail::ThrowOrAbort(std::invalid_argument(
                    "AsyncWaitOptions::realPollInterval must be positive"));
            }
        }

        AsyncClock::duration
        AwaitPredicateOnVirtualClock(const std::function<bool()> &isReady,
                                     const AsyncWaitOptions &options,
                                     bool allowRealWait)
        {
            ValidateWaitOptions(options);
            const auto start = AsyncClock::now();
            const auto deadline = start + options.timeout;

            if (isReady())
            {
                return AsyncClock::now() - start;
            }

            std::size_t steps = 0;
            for (;;)
            {
                if (isReady())
                {
                    return AsyncClock::now() - start;
                }

                const auto now = AsyncClock::now();
                if (options.step.has_value())
                {
                    if (now >= deadline)
                    {
                        break;
                    }
                    if (++steps > options.maxSteps)
                    {
                        Detail::ThrowOrAbort(AsyncTimeoutError(
                            AsyncClock::now() - start,
                            options.timeout,
                            AsyncClock::Pending(),
                            "exceeded maxSteps ("
                                + std::to_string(options.maxSteps) + ")"));
                    }
                    const auto next = std::min(deadline, now + *options.step);
                    AsyncClock::AdvanceTo(next);
                    continue;
                }

                if (AsyncClock::AdvanceNextBefore(deadline))
                {
                    if (++steps > options.maxSteps)
                    {
                        Detail::ThrowOrAbort(AsyncTimeoutError(
                            AsyncClock::now() - start,
                            options.timeout,
                            AsyncClock::Pending(),
                            "exceeded maxSteps ("
                                + std::to_string(options.maxSteps)
                                + "); a timer keeps rescheduling"));
                    }
                    continue;
                }

                if (now < deadline)
                {
                    AsyncClock::AdvanceTo(deadline);
                    if (isReady())
                    {
                        return AsyncClock::now() - start;
                    }
                }
                break;
            }

            if (allowRealWait
                && options.realTimeout > std::chrono::milliseconds::zero())
            {
                const auto realStart = std::chrono::steady_clock::now();
                const auto realDeadline = realStart + options.realTimeout;
                while (std::chrono::steady_clock::now() < realDeadline)
                {
                    if (isReady())
                    {
                        return AsyncClock::now() - start;
                    }
                    if (AsyncClock::AdvanceNextBefore(deadline))
                    {
                        if (isReady())
                        {
                            return AsyncClock::now() - start;
                        }
                        continue;
                    }
                    std::this_thread::sleep_for(options.realPollInterval);
                }
                if (isReady())
                {
                    return AsyncClock::now() - start;
                }
            }

            Detail::ThrowOrAbort(AsyncTimeoutError(AsyncClock::now() - start,
                                                   options.timeout,
                                                   AsyncClock::Pending()));
        }

        bool
        ExpectNeverReadyOnVirtualClock(const std::function<bool()> &isReady,
                                       AsyncClock::duration duration,
                                       std::optional<AsyncClock::duration> step,
                                       std::size_t maxSteps)
        {
            if (duration < AsyncClock::duration::zero())
            {
                Detail::ThrowOrAbort(std::invalid_argument(
                    "ExpectNeverReady: duration must not be negative"));
            }
            if (step.has_value() && *step <= AsyncClock::duration::zero())
            {
                Detail::ThrowOrAbort(std::invalid_argument(
                    "ExpectNeverReady: step must be positive"));
            }
            if (maxSteps == 0)
            {
                Detail::ThrowOrAbort(std::invalid_argument(
                    "ExpectNeverReady: maxSteps must be positive"));
            }

            const auto start = AsyncClock::now();
            const auto deadline = start + duration;
            if (isReady())
            {
                return false;
            }

            std::size_t steps = 0;
            for (;;)
            {
                const auto now = AsyncClock::now();
                if (step.has_value())
                {
                    if (now >= deadline)
                    {
                        break;
                    }
                    if (++steps > maxSteps)
                    {
                        Detail::ThrowOrAbort(std::runtime_error(
                            "ExpectNeverReady: exceeded maxSteps"));
                    }
                    const auto next = std::min(deadline, now + *step);
                    AsyncClock::AdvanceTo(next);
                    if (isReady())
                    {
                        return false;
                    }
                    continue;
                }

                if (AsyncClock::AdvanceNextBefore(deadline))
                {
                    if (++steps > maxSteps)
                    {
                        Detail::ThrowOrAbort(std::runtime_error(
                            "ExpectNeverReady: exceeded maxSteps"));
                    }
                    if (isReady())
                    {
                        return false;
                    }
                    continue;
                }

                if (now < deadline)
                {
                    AsyncClock::AdvanceTo(deadline);
                }
                break;
            }

            return !isReady();
        }

        void
        ReportAsyncAssertionResult(const char *macroName,
                                   const Catch::SourceLineInfo &line,
                                   const char *expression,
                                   Catch::ResultDisposition::Flags disposition,
                                   bool passed,
                                   std::string message)
        {
            Catch::AssertionHandler handler(macroName,
                                            line,
                                            expression,
                                            disposition);
            if (passed)
            {
                handler.handleExpr(Catch::Decomposer{} <= true);
            }
            else
            {
                handler.handleMessage(Catch::ResultWas::ExplicitFailure,
                                      std::move(message));
            }
            handler.complete();
        }
    } // namespace Detail

    AsyncClock::TimerId
    AsyncExecutor::Post(std::function<void()> task) const
    {
        return AsyncClock::After(AsyncClock::duration::zero(), std::move(task));
    }

    AsyncClock::TimerId
    AsyncExecutor::PostAfter(AsyncClock::duration delay,
                             std::function<void()> task) const
    {
        return AsyncClock::After(delay, std::move(task));
    }

    bool
    AsyncExecutor::Cancel(AsyncClock::TimerId id) const
    {
        return AsyncClock::Cancel(id);
    }

    void
    AsyncExecutor::RunPending() const
    {
        AsyncClock::Advance(AsyncClock::duration::zero());
    }

    void
    AsyncExecutor::RunFor(AsyncClock::duration span) const
    {
        AsyncClock::Advance(span);
    }

    std::size_t
    AsyncExecutor::RunUntilIdle(std::size_t limit) const
    {
        return AsyncClock::RunUntilIdle(limit);
    }

    std::size_t
    AsyncExecutor::Pending() const
    {
        return AsyncClock::Pending();
    }
} // namespace Canonique::Catch3
