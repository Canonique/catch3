// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Internal/AssertionHandler.hpp>
#include <Progmasoft/Catch3/Internal/CompilerCapabilities.hpp>
#include <Progmasoft/Catch3/Internal/SourceLineInfo.hpp>
#include <Progmasoft/Catch3/VirtualClock.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

// Deterministic asynchronous testing on VirtualClock:
//
// - `AsyncPromise<T>` / `AsyncFuture<T>`: thread-safe promises and futures with
//   value, exception, cancellation, and `.Then(...)` continuation support.
// - `MakeDelayedFuture`, `WhenAll`, `WhenAny`: composable async combinators
//   scheduled on `VirtualClock`.
// - `CallbackProbe<Args...>`: records callback invocations with their
//   `VirtualClock::now()` timestamps and captured arguments.
// - `AsyncExecutor`: virtual-clock-backed task scheduler (`Post`, `PostAfter`,
//   `PostAsync`, `PostAfterAsync`, `RunPending`, `RunFor`, `RunUntilIdle`).
// - `Await`, `AwaitUntil`, `AwaitCalls`, `ExpectNeverReady`: await futures
//   (`AsyncFuture<T>`, `std::future<T>`, `std::shared_future<T>`), callbacks,
//   and predicates with virtual-time limits without sleeping in real time.
// - `CATCH3_AWAIT_REQUIRE` / `CATCH3_AWAIT_CHECK` and
//   `CATCH3_AWAIT_TIMEOUT_REQUIRE` / `CATCH3_AWAIT_TIMEOUT_CHECK`: assertion
//   macros reporting virtual elapsed time and pending timer counts.

namespace Canonique::Catch3
{
    using AsyncClock = Progmasoft::Catch3::VirtualClock;

    /// Options controlling how `Await` and `AwaitUntil` advance `VirtualClock`.
    struct AsyncWaitOptions final
    {
        /// Maximum virtual time allowed before throwing `AsyncTimeoutError`.
        AsyncClock::duration timeout = std::chrono::seconds(5);

        /// Optional fixed virtual step size. When unset, `Await` jumps
        /// directly from one due `VirtualClock` timer to the next until the
        /// deadline, avoiding unnecessary polling iterations.
        std::optional<AsyncClock::duration> step;

        /// Maximum number of virtual clock steps before aborting against
        /// runaway zero-delay rescheduling timers.
        std::size_t maxSteps = 100000;

        /// Real-time wall-clock safety limit used only when awaiting a
        /// `std::future` or `std::shared_future` with no pending virtual
        /// timers.
        std::chrono::milliseconds realTimeout = std::chrono::seconds(5);

        /// Real-time poll interval used while waiting for an external thread
        /// to fulfill a `std::future` or `std::shared_future`.
        std::chrono::microseconds realPollInterval
            = std::chrono::microseconds(500);
    };

    /// Thrown when an awaited async operation does not complete within its
    /// virtual time limit.
    class AsyncTimeoutError final: public std::runtime_error
    {
    public:
        AsyncTimeoutError(AsyncClock::duration elapsed,
                          AsyncClock::duration timeout,
                          std::size_t pendingTimers,
                          const std::string &detail = {});
        AsyncTimeoutError(const AsyncTimeoutError &) = default;
        AsyncTimeoutError(AsyncTimeoutError &&) noexcept = default;
        AsyncTimeoutError &
        operator=(const AsyncTimeoutError &) = default;
        AsyncTimeoutError &
        operator=(AsyncTimeoutError &&) noexcept = default;
        ~AsyncTimeoutError() override;

        [[nodiscard]] AsyncClock::duration
        VirtualElapsed() const noexcept
        {
            return elapsed_;
        }

        [[nodiscard]] AsyncClock::duration
        Timeout() const noexcept
        {
            return timeout_;
        }

        [[nodiscard]] std::size_t
        PendingTimers() const noexcept
        {
            return pendingTimers_;
        }

    private:
        AsyncClock::duration elapsed_;
        AsyncClock::duration timeout_;
        std::size_t pendingTimers_;
    };

    /// Thrown when `Get()` or `Await()` observes a cancelled `AsyncFuture`.
    class AsyncCancelledError final: public std::runtime_error
    {
    public:
        explicit AsyncCancelledError(const std::string &message
                                     = "Async operation was cancelled");
        AsyncCancelledError(const AsyncCancelledError &) = default;
        AsyncCancelledError(AsyncCancelledError &&) noexcept = default;
        AsyncCancelledError &
        operator=(const AsyncCancelledError &) = default;
        AsyncCancelledError &
        operator=(AsyncCancelledError &&) noexcept = default;
        ~AsyncCancelledError() override;
    };

    namespace Detail
    {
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

        [[noreturn]] inline void
        RethrowOrAbort(const std::exception_ptr &exception)
        {
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
            std::rethrow_exception(exception);
#else
            (void)exception;
            std::fputs(
                "AsyncFuture: exception thrown with exceptions disabled\n",
                stderr);
            std::abort();
#endif
        }

        [[nodiscard]] std::string
        FormatVirtualDuration(AsyncClock::duration span);

        [[nodiscard]] std::string
        BuildTimeoutMessage(AsyncClock::duration elapsed,
                            AsyncClock::duration timeout,
                            std::size_t pendingTimers,
                            const std::string &detail);

        void
        ValidateWaitOptions(const AsyncWaitOptions &options);

        [[nodiscard]] AsyncClock::duration
        AwaitPredicateOnVirtualClock(const std::function<bool()> &isReady,
                                     const AsyncWaitOptions &options,
                                     bool allowRealWait);

        [[nodiscard]] bool
        ExpectNeverReadyOnVirtualClock(const std::function<bool()> &isReady,
                                       AsyncClock::duration duration,
                                       std::optional<AsyncClock::duration> step,
                                       std::size_t maxSteps);

        void
        ReportAsyncAssertionResult(const char *macroName,
                                   const Catch::SourceLineInfo &line,
                                   const char *expression,
                                   Catch::ResultDisposition::Flags disposition,
                                   bool passed,
                                   std::string message);

        enum class AsyncStateKind : std::uint8_t
        {
            kPending,
            kValue,
            kException,
            kCancelled,
        };

        template<typename T>
        class AsyncSharedState final
        {
        public:
            [[nodiscard]] bool
            IsReady() const
            {
                std::scoped_lock<std::mutex> lock(mutex_);
                return kind_ != AsyncStateKind::kPending;
            }

            [[nodiscard]] AsyncStateKind
            State() const
            {
                std::scoped_lock<std::mutex> lock(mutex_);
                return kind_;
            }

            [[nodiscard]] std::exception_ptr
            StoredException() const
            {
                std::scoped_lock<std::mutex> lock(mutex_);
                return exception_;
            }

            bool
            TrySetValue(T value)
            {
                std::vector<std::function<void()>> pendingCallbacks;
                {
                    std::scoped_lock<std::mutex> lock(mutex_);
                    if (kind_ != AsyncStateKind::kPending)
                    {
                        return false;
                    }
                    value_.emplace(std::move(value));
                    kind_ = AsyncStateKind::kValue;
                    pendingCallbacks.swap(callbacks_);
                }
                for (const auto &callback : pendingCallbacks)
                {
                    callback();
                }
                return true;
            }

            bool
            TrySetException(std::exception_ptr exception)
            {
                std::vector<std::function<void()>> pendingCallbacks;
                {
                    std::scoped_lock<std::mutex> lock(mutex_);
                    if (kind_ != AsyncStateKind::kPending)
                    {
                        return false;
                    }
                    exception_ = std::move(exception);
                    kind_ = AsyncStateKind::kException;
                    pendingCallbacks.swap(callbacks_);
                }
                for (const auto &callback : pendingCallbacks)
                {
                    callback();
                }
                return true;
            }

            bool
            TryCancel()
            {
                std::vector<std::function<void()>> pendingCallbacks;
                {
                    std::scoped_lock<std::mutex> lock(mutex_);
                    if (kind_ != AsyncStateKind::kPending)
                    {
                        return false;
                    }
                    kind_ = AsyncStateKind::kCancelled;
                    pendingCallbacks.swap(callbacks_);
                }
                for (const auto &callback : pendingCallbacks)
                {
                    callback();
                }
                return true;
            }

            void
            OnComplete(std::function<void()> callback)
            {
                std::function<void()> immediate;
                {
                    std::scoped_lock<std::mutex> lock(mutex_);
                    if (kind_ == AsyncStateKind::kPending)
                    {
                        callbacks_.push_back(std::move(callback));
                    }
                    else
                    {
                        immediate = std::move(callback);
                    }
                }
                if (immediate)
                {
                    immediate();
                }
            }

            T
            Consume()
            {
                std::scoped_lock<std::mutex> lock(mutex_);
                switch (kind_)
                {
                    case AsyncStateKind::kPending:
                        Detail::ThrowOrAbort(std::logic_error(
                            "AsyncFuture::Get: future is not ready"));
                    case AsyncStateKind::kCancelled:
                        Detail::ThrowOrAbort(AsyncCancelledError());
                    case AsyncStateKind::kException:
                        Detail::RethrowOrAbort(exception_);
                    case AsyncStateKind::kValue:
                        return *value_;
                }
                Detail::ThrowOrAbort(
                    std::logic_error("AsyncFuture::Get: invalid state"));
            }

            std::optional<T>
            TryGetValue() const
            {
                std::scoped_lock<std::mutex> lock(mutex_);
                if (kind_ == AsyncStateKind::kValue)
                {
                    return value_;
                }
                return std::nullopt;
            }

        private:
            mutable std::mutex mutex_;
            AsyncStateKind kind_ = AsyncStateKind::kPending;
            std::optional<T> value_;
            std::exception_ptr exception_;
            std::vector<std::function<void()>> callbacks_;
        };

        template<>
        class AsyncSharedState<void> final
        {
        public:
            [[nodiscard]] bool
            IsReady() const
            {
                std::scoped_lock<std::mutex> lock(mutex_);
                return kind_ != AsyncStateKind::kPending;
            }

            [[nodiscard]] AsyncStateKind
            State() const
            {
                std::scoped_lock<std::mutex> lock(mutex_);
                return kind_;
            }

            [[nodiscard]] std::exception_ptr
            StoredException() const
            {
                std::scoped_lock<std::mutex> lock(mutex_);
                return exception_;
            }

            bool
            TrySetValue()
            {
                std::vector<std::function<void()>> pendingCallbacks;
                {
                    std::scoped_lock<std::mutex> lock(mutex_);
                    if (kind_ != AsyncStateKind::kPending)
                    {
                        return false;
                    }
                    kind_ = AsyncStateKind::kValue;
                    pendingCallbacks.swap(callbacks_);
                }
                for (const auto &callback : pendingCallbacks)
                {
                    callback();
                }
                return true;
            }

            bool
            TrySetException(std::exception_ptr exception)
            {
                std::vector<std::function<void()>> pendingCallbacks;
                {
                    std::scoped_lock<std::mutex> lock(mutex_);
                    if (kind_ != AsyncStateKind::kPending)
                    {
                        return false;
                    }
                    exception_ = std::move(exception);
                    kind_ = AsyncStateKind::kException;
                    pendingCallbacks.swap(callbacks_);
                }
                for (const auto &callback : pendingCallbacks)
                {
                    callback();
                }
                return true;
            }

            bool
            TryCancel()
            {
                std::vector<std::function<void()>> pendingCallbacks;
                {
                    std::scoped_lock<std::mutex> lock(mutex_);
                    if (kind_ != AsyncStateKind::kPending)
                    {
                        return false;
                    }
                    kind_ = AsyncStateKind::kCancelled;
                    pendingCallbacks.swap(callbacks_);
                }
                for (const auto &callback : pendingCallbacks)
                {
                    callback();
                }
                return true;
            }

            void
            OnComplete(std::function<void()> callback)
            {
                std::function<void()> immediate;
                {
                    std::scoped_lock<std::mutex> lock(mutex_);
                    if (kind_ == AsyncStateKind::kPending)
                    {
                        callbacks_.push_back(std::move(callback));
                    }
                    else
                    {
                        immediate = std::move(callback);
                    }
                }
                if (immediate)
                {
                    immediate();
                }
            }

            void
            Consume()
            {
                std::scoped_lock<std::mutex> lock(mutex_);
                switch (kind_)
                {
                    case AsyncStateKind::kPending:
                        Detail::ThrowOrAbort(std::logic_error(
                            "AsyncFuture::Get: future is not ready"));
                    case AsyncStateKind::kCancelled:
                        Detail::ThrowOrAbort(AsyncCancelledError());
                    case AsyncStateKind::kException:
                        Detail::RethrowOrAbort(exception_);
                    case AsyncStateKind::kValue:
                        return;
                }
                Detail::ThrowOrAbort(
                    std::logic_error("AsyncFuture::Get: invalid state"));
            }

        private:
            mutable std::mutex mutex_;
            AsyncStateKind kind_ = AsyncStateKind::kPending;
            std::exception_ptr exception_;
            std::vector<std::function<void()>> callbacks_;
        };
    } // namespace Detail
} // namespace Canonique::Catch3
