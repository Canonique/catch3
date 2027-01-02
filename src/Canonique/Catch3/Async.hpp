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
        AsyncClock::duration Timeout = std::chrono::seconds(5);

        /// Optional fixed virtual step size. When unset, `Await` jumps
        /// directly from one due `VirtualClock` timer to the next until the
        /// deadline, avoiding unnecessary polling iterations.
        std::optional<AsyncClock::duration> Step;

        /// Maximum number of virtual clock steps before aborting against
        /// runaway zero-delay rescheduling timers.
        std::size_t MaxSteps = 100000;

        /// Real-time wall-clock safety limit used only when awaiting a
        /// `std::future` or `std::shared_future` with no pending virtual
        /// timers.
        std::chrono::milliseconds RealTimeout = std::chrono::seconds(5);

        /// Real-time poll interval used while waiting for an external thread
        /// to fulfill a `std::future` or `std::shared_future`.
        std::chrono::microseconds RealPollInterval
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
        struct AsyncSharedState final
        {
            std::mutex Mutex;
            AsyncStateKind Kind = AsyncStateKind::kPending;
            std::optional<T> Value;
            std::exception_ptr Exception;
            std::vector<std::function<void()>> Callbacks;

            [[nodiscard]] bool
            IsReady() const
            {
                std::scoped_lock<std::mutex> lock(
                    const_cast<std::mutex &>(Mutex));
                return Kind != AsyncStateKind::kPending;
            }

            [[nodiscard]] AsyncStateKind
            State() const
            {
                std::scoped_lock<std::mutex> lock(
                    const_cast<std::mutex &>(Mutex));
                return Kind;
            }

            bool
            TrySetValue(T value)
            {
                std::vector<std::function<void()>> callbacks;
                {
                    std::scoped_lock<std::mutex> lock(Mutex);
                    if (Kind != AsyncStateKind::kPending)
                    {
                        return false;
                    }
                    Value.emplace(std::move(value));
                    Kind = AsyncStateKind::kValue;
                    callbacks.swap(Callbacks);
                }
                for (const auto &callback : callbacks)
                {
                    callback();
                }
                return true;
            }

            bool
            TrySetException(std::exception_ptr exception)
            {
                std::vector<std::function<void()>> callbacks;
                {
                    std::scoped_lock<std::mutex> lock(Mutex);
                    if (Kind != AsyncStateKind::kPending)
                    {
                        return false;
                    }
                    Exception = std::move(exception);
                    Kind = AsyncStateKind::kException;
                    callbacks.swap(Callbacks);
                }
                for (const auto &callback : callbacks)
                {
                    callback();
                }
                return true;
            }

            bool
            TryCancel()
            {
                std::vector<std::function<void()>> callbacks;
                {
                    std::scoped_lock<std::mutex> lock(Mutex);
                    if (Kind != AsyncStateKind::kPending)
                    {
                        return false;
                    }
                    Kind = AsyncStateKind::kCancelled;
                    callbacks.swap(Callbacks);
                }
                for (const auto &callback : callbacks)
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
                    std::scoped_lock<std::mutex> lock(Mutex);
                    if (Kind == AsyncStateKind::kPending)
                    {
                        Callbacks.push_back(std::move(callback));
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
                std::scoped_lock<std::mutex> lock(Mutex);
                switch (Kind)
                {
                    case AsyncStateKind::kPending:
                        Detail::ThrowOrAbort(std::logic_error(
                            "AsyncFuture::Get: future is not ready"));
                    case AsyncStateKind::kCancelled:
                        Detail::ThrowOrAbort(AsyncCancelledError());
                    case AsyncStateKind::kException:
                        Detail::RethrowOrAbort(Exception);
                    case AsyncStateKind::kValue:
                        return *Value;
                }
                Detail::ThrowOrAbort(
                    std::logic_error("AsyncFuture::Get: invalid state"));
            }

            std::optional<T>
            TryGetValue() const
            {
                std::scoped_lock<std::mutex> lock(
                    const_cast<std::mutex &>(Mutex));
                if (Kind == AsyncStateKind::kValue)
                {
                    return Value;
                }
                return std::nullopt;
            }
        };

        template<>
        struct AsyncSharedState<void> final
        {
            std::mutex Mutex;
            AsyncStateKind Kind = AsyncStateKind::kPending;
            std::exception_ptr Exception;
            std::vector<std::function<void()>> Callbacks;

            [[nodiscard]] bool
            IsReady() const
            {
                std::scoped_lock<std::mutex> lock(
                    const_cast<std::mutex &>(Mutex));
                return Kind != AsyncStateKind::kPending;
            }

            [[nodiscard]] AsyncStateKind
            State() const
            {
                std::scoped_lock<std::mutex> lock(
                    const_cast<std::mutex &>(Mutex));
                return Kind;
            }

            bool
            TrySetValue()
            {
                std::vector<std::function<void()>> callbacks;
                {
                    std::scoped_lock<std::mutex> lock(Mutex);
                    if (Kind != AsyncStateKind::kPending)
                    {
                        return false;
                    }
                    Kind = AsyncStateKind::kValue;
                    callbacks.swap(Callbacks);
                }
                for (const auto &callback : callbacks)
                {
                    callback();
                }
                return true;
            }

            bool
            TrySetException(std::exception_ptr exception)
            {
                std::vector<std::function<void()>> callbacks;
                {
                    std::scoped_lock<std::mutex> lock(Mutex);
                    if (Kind != AsyncStateKind::kPending)
                    {
                        return false;
                    }
                    Exception = std::move(exception);
                    Kind = AsyncStateKind::kException;
                    callbacks.swap(Callbacks);
                }
                for (const auto &callback : callbacks)
                {
                    callback();
                }
                return true;
            }

            bool
            TryCancel()
            {
                std::vector<std::function<void()>> callbacks;
                {
                    std::scoped_lock<std::mutex> lock(Mutex);
                    if (Kind != AsyncStateKind::kPending)
                    {
                        return false;
                    }
                    Kind = AsyncStateKind::kCancelled;
                    callbacks.swap(Callbacks);
                }
                for (const auto &callback : callbacks)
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
                    std::scoped_lock<std::mutex> lock(Mutex);
                    if (Kind == AsyncStateKind::kPending)
                    {
                        Callbacks.push_back(std::move(callback));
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
                std::scoped_lock<std::mutex> lock(Mutex);
                switch (Kind)
                {
                    case AsyncStateKind::kPending:
                        Detail::ThrowOrAbort(std::logic_error(
                            "AsyncFuture::Get: future is not ready"));
                    case AsyncStateKind::kCancelled:
                        Detail::ThrowOrAbort(AsyncCancelledError());
                    case AsyncStateKind::kException:
                        Detail::RethrowOrAbort(Exception);
                    case AsyncStateKind::kValue:
                        return;
                }
                Detail::ThrowOrAbort(
                    std::logic_error("AsyncFuture::Get: invalid state"));
            }
        };
    } // namespace Detail

    template<typename T>
    class AsyncPromise;

    /// A future completed asynchronously by an `AsyncPromise<T>`, a
    /// `VirtualClock` timer, an `AsyncExecutor`, or a background thread.
    template<typename T>
    class AsyncFuture final
    {
    public:
        AsyncFuture() = default;

        explicit AsyncFuture(
            std::shared_ptr<Detail::AsyncSharedState<T>> state) noexcept
            : state_(std::move(state))
        {}

        [[nodiscard]] bool
        Valid() const noexcept
        {
            return state_ != nullptr;
        }

        [[nodiscard]] bool
        IsReady() const
        {
            return state_ != nullptr && state_->IsReady();
        }

        [[nodiscard]] bool
        HasValue() const
        {
            return state_ != nullptr
                   && state_->State() == Detail::AsyncStateKind::kValue;
        }

        [[nodiscard]] bool
        HasException() const
        {
            return state_ != nullptr
                   && state_->State() == Detail::AsyncStateKind::kException;
        }

        [[nodiscard]] bool
        IsCancelled() const
        {
            return state_ != nullptr
                   && state_->State() == Detail::AsyncStateKind::kCancelled;
        }

        /// Returns the stored value if ready, rethrows any stored exception, or
        /// throws `AsyncCancelledError` / `std::logic_error` otherwise.
        T
        Get() const
        {
            if (state_ == nullptr)
            {
                Detail::ThrowOrAbort(
                    std::logic_error("AsyncFuture::Get: empty future"));
            }
            return state_->Consume();
        }

        /// Returns the value if resolved with a value, otherwise
        /// `std::nullopt`.
        [[nodiscard]] std::optional<T>
        TryGet() const
        {
            if (state_ == nullptr)
            {
                return std::nullopt;
            }
            return state_->TryGetValue();
        }

        /// Registers `callback` to run when this future resolves (or runs it
        /// immediately if already resolved).
        void
        OnComplete(std::function<void()> callback) const
        {
            if (state_ == nullptr)
            {
                Detail::ThrowOrAbort(
                    std::logic_error("AsyncFuture::OnComplete: empty future"));
            }
            state_->OnComplete(std::move(callback));
        }

        /// Chains a continuation `fn(T)` that runs once this future resolves
        /// with a value, propagating exceptions and cancellation automatically.
        template<typename Fn>
        auto
        Then(Fn &&fn) const
            -> AsyncFuture<std::decay_t<std::invoke_result_t<Fn, T>>>
        {
            using Result = std::decay_t<std::invoke_result_t<Fn, T>>;
            if (state_ == nullptr)
            {
                Detail::ThrowOrAbort(
                    std::logic_error("AsyncFuture::Then: empty future"));
            }
            auto next = std::make_shared<AsyncPromise<Result>>();
            auto source = state_;
            auto func
                = std::make_shared<std::decay_t<Fn>>(std::forward<Fn>(fn));
            source->OnComplete([source, next, func] {
                const auto kind = source->State();
                if (kind == Detail::AsyncStateKind::kCancelled)
                {
                    next->Cancel();
                    return;
                }
                if (kind == Detail::AsyncStateKind::kException)
                {
                    std::exception_ptr error;
                    {
                        std::scoped_lock<std::mutex> lock(source->Mutex);
                        error = source->Exception;
                    }
                    next->TrySetException(error);
                    return;
                }
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
                try
                {
                    if constexpr (std::is_void_v<Result>)
                    {
                        (*func)(source->Consume());
                        next->TrySetValue();
                    }
                    else
                    {
                        next->TrySetValue((*func)(source->Consume()));
                    }
                }
                catch (...)
                {
                    next->TrySetException(std::current_exception());
                }
#else
                if constexpr (std::is_void_v<Result>)
                {
                    (*func)(source->Consume());
                    next->TrySetValue();
                }
                else
                {
                    next->TrySetValue((*func)(source->Consume()));
                }
#endif
            });
            return next->GetFuture();
        }

    private:
        std::shared_ptr<Detail::AsyncSharedState<T>> state_;
    };

    /// `void` specialization of `AsyncFuture`.
    template<>
    class AsyncFuture<void> final
    {
    public:
        AsyncFuture() = default;

        explicit AsyncFuture(
            std::shared_ptr<Detail::AsyncSharedState<void>> state) noexcept
            : state_(std::move(state))
        {}

        [[nodiscard]] bool
        Valid() const noexcept
        {
            return state_ != nullptr;
        }

        [[nodiscard]] bool
        IsReady() const
        {
            return state_ != nullptr && state_->IsReady();
        }

        [[nodiscard]] bool
        HasValue() const
        {
            return state_ != nullptr
                   && state_->State() == Detail::AsyncStateKind::kValue;
        }

        [[nodiscard]] bool
        HasException() const
        {
            return state_ != nullptr
                   && state_->State() == Detail::AsyncStateKind::kException;
        }

        [[nodiscard]] bool
        IsCancelled() const
        {
            return state_ != nullptr
                   && state_->State() == Detail::AsyncStateKind::kCancelled;
        }

        void
        Get() const
        {
            if (state_ == nullptr)
            {
                Detail::ThrowOrAbort(
                    std::logic_error("AsyncFuture::Get: empty future"));
            }
            state_->Consume();
        }

        void
        OnComplete(std::function<void()> callback) const
        {
            if (state_ == nullptr)
            {
                Detail::ThrowOrAbort(
                    std::logic_error("AsyncFuture::OnComplete: empty future"));
            }
            state_->OnComplete(std::move(callback));
        }

        template<typename Fn>
        auto
        Then(Fn &&fn) const
            -> AsyncFuture<std::decay_t<std::invoke_result_t<Fn>>>
        {
            using Result = std::decay_t<std::invoke_result_t<Fn>>;
            if (state_ == nullptr)
            {
                Detail::ThrowOrAbort(
                    std::logic_error("AsyncFuture::Then: empty future"));
            }
            auto next = std::make_shared<AsyncPromise<Result>>();
            auto source = state_;
            auto func
                = std::make_shared<std::decay_t<Fn>>(std::forward<Fn>(fn));
            source->OnComplete([source, next, func] {
                const auto kind = source->State();
                if (kind == Detail::AsyncStateKind::kCancelled)
                {
                    next->Cancel();
                    return;
                }
                if (kind == Detail::AsyncStateKind::kException)
                {
                    std::exception_ptr error;
                    {
                        std::scoped_lock<std::mutex> lock(source->Mutex);
                        error = source->Exception;
                    }
                    next->TrySetException(error);
                    return;
                }
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
                try
                {
                    if constexpr (std::is_void_v<Result>)
                    {
                        (*func)();
                        next->TrySetValue();
                    }
                    else
                    {
                        next->TrySetValue((*func)());
                    }
                }
                catch (...)
                {
                    next->TrySetException(std::current_exception());
                }
#else
                if constexpr (std::is_void_v<Result>)
                {
                    (*func)();
                    next->TrySetValue();
                }
                else
                {
                    next->TrySetValue((*func)());
                }
#endif
            });
            return next->GetFuture();
        }

    private:
        std::shared_ptr<Detail::AsyncSharedState<void>> state_;
    };

    /// The producer side of an `AsyncFuture<T>`.
    template<typename T>
    class AsyncPromise final
    {
    public:
        AsyncPromise()
            : state_(std::make_shared<Detail::AsyncSharedState<T>>())
        {}

        [[nodiscard]] AsyncFuture<T>
        GetFuture() const noexcept
        {
            return AsyncFuture<T>(state_);
        }

        [[nodiscard]] bool
        IsResolved() const
        {
            return state_->IsReady();
        }

        void
        SetValue(T value)
        {
            if (!state_->TrySetValue(std::move(value)))
            {
                Detail::ThrowOrAbort(std::logic_error(
                    "AsyncPromise::SetValue: promise already resolved"));
            }
        }

        bool
        TrySetValue(T value)
        {
            return state_->TrySetValue(std::move(value));
        }

        void
        SetException(std::exception_ptr exception)
        {
            if (!state_->TrySetException(std::move(exception)))
            {
                Detail::ThrowOrAbort(std::logic_error(
                    "AsyncPromise::SetException: promise already resolved"));
            }
        }

        bool
        TrySetException(std::exception_ptr exception)
        {
            return state_->TrySetException(std::move(exception));
        }

        bool
        Cancel()
        {
            return state_->TryCancel();
        }

    private:
        std::shared_ptr<Detail::AsyncSharedState<T>> state_;
    };

    /// `void` specialization of `AsyncPromise`.
    template<>
    class AsyncPromise<void> final
    {
    public:
        AsyncPromise()
            : state_(std::make_shared<Detail::AsyncSharedState<void>>())
        {}

        [[nodiscard]] AsyncFuture<void>
        GetFuture() const noexcept
        {
            return AsyncFuture<void>(state_);
        }

        [[nodiscard]] bool
        IsResolved() const
        {
            return state_->IsReady();
        }

        void
        SetValue()
        {
            if (!state_->TrySetValue())
            {
                Detail::ThrowOrAbort(std::logic_error(
                    "AsyncPromise::SetValue: promise already resolved"));
            }
        }

        bool
        TrySetValue()
        {
            return state_->TrySetValue();
        }

        void
        SetException(std::exception_ptr exception)
        {
            if (!state_->TrySetException(std::move(exception)))
            {
                Detail::ThrowOrAbort(std::logic_error(
                    "AsyncPromise::SetException: promise already resolved"));
            }
        }

        bool
        TrySetException(std::exception_ptr exception)
        {
            return state_->TrySetException(std::move(exception));
        }

        bool
        Cancel()
        {
            return state_->TryCancel();
        }

    private:
        std::shared_ptr<Detail::AsyncSharedState<void>> state_;
    };

    /// Creates an already-resolved `AsyncFuture<T>`.
    template<typename T>
    [[nodiscard]] AsyncFuture<std::decay_t<T>>
    MakeReadyFuture(T &&value)
    {
        AsyncPromise<std::decay_t<T>> promise;
        promise.SetValue(std::forward<T>(value));
        return promise.GetFuture();
    }

    /// Creates an already-resolved `AsyncFuture<void>`.
    [[nodiscard]] inline AsyncFuture<void>
    MakeReadyFuture()
    {
        AsyncPromise<void> promise;
        promise.SetValue();
        return promise.GetFuture();
    }

    /// Creates an already-failed `AsyncFuture<T>`.
    template<typename T>
    [[nodiscard]] AsyncFuture<T>
    MakeFailedFuture(std::exception_ptr exception)
    {
        AsyncPromise<T> promise;
        promise.SetException(std::move(exception));
        return promise.GetFuture();
    }

    /// Schedules `fn()` on `VirtualClock::After(delay, ...)` and returns an
    /// `AsyncFuture` holding its result or exception.
    template<typename Fn>
    [[nodiscard]] auto
    MakeDelayedFuture(AsyncClock::duration delay, Fn &&fn)
        -> AsyncFuture<std::decay_t<std::invoke_result_t<Fn>>>
    {
        using Result = std::decay_t<std::invoke_result_t<Fn>>;
        auto promise = std::make_shared<AsyncPromise<Result>>();
        auto func = std::make_shared<std::decay_t<Fn>>(std::forward<Fn>(fn));
        AsyncClock::After(delay, [promise, func] {
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
            try
            {
                if constexpr (std::is_void_v<Result>)
                {
                    (*func)();
                    promise->TrySetValue();
                }
                else
                {
                    promise->TrySetValue((*func)());
                }
            }
            catch (...)
            {
                promise->TrySetException(std::current_exception());
            }
#else
                if constexpr (std::is_void_v<Result>)
                {
                    (*func)();
                    promise->TrySetValue();
                }
                else
                {
                    promise->TrySetValue((*func)());
                }
#endif
        });
        return promise->GetFuture();
    }

    /// Resolves with a vector of all values once every input future succeeds,
    /// or fails/cancels with the first error or cancellation observed.
    template<typename T>
    [[nodiscard]] AsyncFuture<std::vector<T>>
    WhenAll(const std::vector<AsyncFuture<T>> &futures)
    {
        if (futures.empty())
        {
            return MakeReadyFuture(std::vector<T>{});
        }
        struct JoinState final
        {
            std::mutex Mutex;
            std::size_t Remaining = 0;
            std::vector<std::optional<T>> Values;
            AsyncPromise<std::vector<T>> Output;
        };
        auto join = std::make_shared<JoinState>();
        join->Remaining = futures.size();
        join->Values.resize(futures.size());

        for (std::size_t index = 0; index < futures.size(); ++index)
        {
            const auto &future = futures[index];
            future.OnComplete([join, future, index] {
                if (future.IsCancelled())
                {
                    join->Output.Cancel();
                    return;
                }
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
                try
                {
                    auto value = future.Get();
                    std::vector<T> ready;
                    bool done = false;
                    {
                        std::scoped_lock<std::mutex> lock(join->Mutex);
                        if (join->Output.IsResolved())
                        {
                            return;
                        }
                        join->Values[index].emplace(std::move(value));
                        if (--join->Remaining == 0)
                        {
                            ready.reserve(join->Values.size());
                            for (auto &slot : join->Values)
                            {
                                ready.push_back(std::move(*slot));
                            }
                            done = true;
                        }
                    }
                    if (done)
                    {
                        join->Output.TrySetValue(std::move(ready));
                    }
                }
                catch (...)
                {
                    join->Output.TrySetException(std::current_exception());
                }
#else
                auto value = future.Get();
                std::vector<T> ready;
                bool done = false;
                {
                    std::scoped_lock<std::mutex> lock(join->Mutex);
                    if (join->Output.IsResolved())
                    {
                        return;
                    }
                    join->Values[index].emplace(std::move(value));
                    if (--join->Remaining == 0)
                    {
                        ready.reserve(join->Values.size());
                        for (auto &slot : join->Values)
                        {
                            ready.push_back(std::move(*slot));
                        }
                        done = true;
                    }
                }
                if (done)
                {
                    join->Output.TrySetValue(std::move(ready));
                }
#endif
            });
        }
        return join->Output.GetFuture();
    }

    /// `void` overload of `WhenAll`.
    [[nodiscard]] inline AsyncFuture<void>
    WhenAll(const std::vector<AsyncFuture<void>> &futures)
    {
        if (futures.empty())
        {
            return MakeReadyFuture();
        }
        struct JoinState final
        {
            std::mutex Mutex;
            std::size_t Remaining = 0;
            AsyncPromise<void> Output;
        };
        auto join = std::make_shared<JoinState>();
        join->Remaining = futures.size();

        for (const auto &future : futures)
        {
            future.OnComplete([join, future] {
                if (future.IsCancelled())
                {
                    join->Output.Cancel();
                    return;
                }
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
                try
                {
                    future.Get();
                    bool done = false;
                    {
                        std::scoped_lock<std::mutex> lock(join->Mutex);
                        if (!join->Output.IsResolved()
                            && --join->Remaining == 0)
                        {
                            done = true;
                        }
                    }
                    if (done)
                    {
                        join->Output.TrySetValue();
                    }
                }
                catch (...)
                {
                    join->Output.TrySetException(std::current_exception());
                }
#else
                future.Get();
                bool done = false;
                {
                    std::scoped_lock<std::mutex> lock(join->Mutex);
                    if (!join->Output.IsResolved() && --join->Remaining == 0)
                    {
                        done = true;
                    }
                }
                if (done)
                {
                    join->Output.TrySetValue();
                }
#endif
            });
        }
        return join->Output.GetFuture();
    }

    /// Resolves with `(index, value)` of the first future in `futures` that
    /// completes (propagating its exception or cancellation if it failed).
    template<typename T>
    [[nodiscard]] AsyncFuture<std::pair<std::size_t, T>>
    WhenAny(const std::vector<AsyncFuture<T>> &futures)
    {
        if (futures.empty())
        {
            Detail::ThrowOrAbort(std::invalid_argument(
                "WhenAny: futures vector must not be empty"));
        }
        auto output
            = std::make_shared<AsyncPromise<std::pair<std::size_t, T>>>();
        for (std::size_t index = 0; index < futures.size(); ++index)
        {
            const auto &future = futures[index];
            future.OnComplete([output, future, index] {
                if (output->IsResolved())
                {
                    return;
                }
                if (future.IsCancelled())
                {
                    output->Cancel();
                    return;
                }
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
                try
                {
                    output->TrySetValue(std::make_pair(index, future.Get()));
                }
                catch (...)
                {
                    output->TrySetException(std::current_exception());
                }
#else
                output->TrySetValue(std::make_pair(index, future.Get()));
#endif
            });
        }
        return output->GetFuture();
    }

    /// `void` overload of `WhenAny`, resolving with the winning future's index.
    [[nodiscard]] inline AsyncFuture<std::size_t>
    WhenAny(const std::vector<AsyncFuture<void>> &futures)
    {
        if (futures.empty())
        {
            Detail::ThrowOrAbort(std::invalid_argument(
                "WhenAny: futures vector must not be empty"));
        }
        auto output = std::make_shared<AsyncPromise<std::size_t>>();
        for (std::size_t index = 0; index < futures.size(); ++index)
        {
            const auto &future = futures[index];
            future.OnComplete([output, future, index] {
                if (output->IsResolved())
                {
                    return;
                }
                if (future.IsCancelled())
                {
                    output->Cancel();
                    return;
                }
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
                try
                {
                    future.Get();
                    output->TrySetValue(index);
                }
                catch (...)
                {
                    output->TrySetException(std::current_exception());
                }
#else
                future.Get();
                output->TrySetValue(index);
#endif
            });
        }
        return output->GetFuture();
    }

    /// One recorded invocation of a `CallbackProbe`.
    template<typename... Args>
    struct CallbackRecord final
    {
        AsyncClock::time_point Timestamp;
        std::tuple<std::decay_t<Args>...> ArgsTuple;

        template<std::size_t Index = 0>
        [[nodiscard]] const auto &
        Arg() const noexcept
        {
            return std::get<Index>(ArgsTuple);
        }
    };

    /// Zero-argument specialization of `CallbackRecord`.
    template<>
    struct CallbackRecord<> final
    {
        AsyncClock::time_point Timestamp;
    };

    /// Thread-safe callback recorder timestamped against `VirtualClock`.
    template<typename... Args>
    class CallbackProbe final
    {
    public:
        using Record = CallbackRecord<Args...>;

        CallbackProbe()
            : state_(std::make_shared<Shared>())
        {}

        /// Returns a callable suitable for passing to callback-based APIs.
        [[nodiscard]] std::function<void(Args...)>
        Handler() const
        {
            auto state = state_;
            return [state](Args... args) {
                std::scoped_lock<std::mutex> lock(state->Mutex);
                if constexpr (sizeof...(Args) == 0)
                {
                    state->Records.push_back(Record{ AsyncClock::now() });
                }
                else
                {
                    state->Records.push_back(
                        Record{ AsyncClock::now(),
                                std::make_tuple(std::forward<Args>(args)...) });
                }
            };
        }

        void
        operator()(Args... args) const
        {
            Handler()(std::forward<Args>(args)...);
        }

        [[nodiscard]] std::size_t
        CallCount() const
        {
            std::scoped_lock<std::mutex> lock(state_->Mutex);
            return state_->Records.size();
        }

        [[nodiscard]] bool
        WasCalled() const
        {
            return CallCount() > 0;
        }

        [[nodiscard]] bool
        IsReady() const
        {
            return WasCalled();
        }

        [[nodiscard]] std::vector<Record>
        Calls() const
        {
            std::scoped_lock<std::mutex> lock(state_->Mutex);
            return state_->Records;
        }

        [[nodiscard]] std::optional<Record>
        LastCall() const
        {
            std::scoped_lock<std::mutex> lock(state_->Mutex);
            if (state_->Records.empty())
            {
                return std::nullopt;
            }
            return state_->Records.back();
        }

        void
        Reset()
        {
            std::scoped_lock<std::mutex> lock(state_->Mutex);
            state_->Records.clear();
        }

    private:
        struct Shared final
        {
            std::mutex Mutex;
            std::vector<Record> Records;
        };

        std::shared_ptr<Shared> state_;
    };

    /// Virtual-clock-driven asynchronous task scheduler.
    class AsyncExecutor final
    {
    public:
        /// Posts `task` to execute at the current virtual time on the next run.
        AsyncClock::TimerId
        Post(std::function<void()> task) const;

        /// Posts `task` to execute after `delay` of virtual time.
        AsyncClock::TimerId
        PostAfter(AsyncClock::duration delay, std::function<void()> task) const;

        /// Cancels a previously posted task that has not yet executed.
        bool
        Cancel(AsyncClock::TimerId id) const;

        /// Posts `fn` at zero virtual delay and returns an `AsyncFuture`.
        template<typename Fn>
        [[nodiscard]] auto
        PostAsync(Fn &&fn) const
            -> AsyncFuture<std::decay_t<std::invoke_result_t<Fn>>>
        {
            return MakeDelayedFuture(AsyncClock::duration::zero(),
                                     std::forward<Fn>(fn));
        }

        /// Posts `fn` after `delay` of virtual time and returns an
        /// `AsyncFuture`.
        template<typename Fn>
        [[nodiscard]] auto
        PostAfterAsync(AsyncClock::duration delay, Fn &&fn) const
            -> AsyncFuture<std::decay_t<std::invoke_result_t<Fn>>>
        {
            return MakeDelayedFuture(delay, std::forward<Fn>(fn));
        }

        /// Runs tasks due at the current virtual time (`Advance(0)`).
        void
        RunPending() const;

        /// Advances virtual time by `span`, running all tasks due within it.
        void
        RunFor(AsyncClock::duration span) const;

        /// Runs all pending tasks until none remain (up to `limit`).
        std::size_t
        RunUntilIdle(std::size_t limit = 100000) const;

        /// Number of pending tasks on `VirtualClock`.
        [[nodiscard]] std::size_t
        Pending() const;
    };

    /// Advances `VirtualClock` until `predicate()` returns true, or throws
    /// `AsyncTimeoutError` after `options.Timeout` of virtual time. Returns the
    /// virtual time elapsed.
    template<typename Predicate>
    AsyncClock::duration
    AwaitUntil(Predicate &&predicate, const AsyncWaitOptions &options = {})
    {
        return Detail::AwaitPredicateOnVirtualClock(
            [&predicate]() -> bool {
                return static_cast<bool>(predicate());
            },
            options,
            false);
    }

    /// Convenience overload taking a virtual timeout duration directly.
    template<typename Predicate>
    AsyncClock::duration
    AwaitUntil(Predicate &&predicate, AsyncClock::duration timeout)
    {
        AsyncWaitOptions options;
        options.Timeout = timeout;
        return AwaitUntil(std::forward<Predicate>(predicate), options);
    }

    /// Awaits an `AsyncFuture<T>` on `VirtualClock` and returns its value (or
    /// rethrows its stored exception / throws `AsyncTimeoutError`).
    template<typename T>
    T
    Await(const AsyncFuture<T> &future, const AsyncWaitOptions &options = {})
    {
        if (!future.Valid())
        {
            Detail::ThrowOrAbort(
                std::invalid_argument("Await: AsyncFuture is empty"));
        }
        (void)Detail::AwaitPredicateOnVirtualClock(
            [&future] {
                return future.IsReady();
            },
            options,
            false);
        return future.Get();
    }

    template<typename T>
    T
    Await(const AsyncFuture<T> &future, AsyncClock::duration timeout)
    {
        AsyncWaitOptions options;
        options.Timeout = timeout;
        return Await(future, options);
    }

    /// Awaits a `std::future<T>` while stepping `VirtualClock` timers within
    /// `options.Timeout`, returning its value or throwing `AsyncTimeoutError`.
    template<typename T>
    T
    Await(std::future<T> &future, const AsyncWaitOptions &options = {})
    {
        if (!future.valid())
        {
            Detail::ThrowOrAbort(
                std::invalid_argument("Await: std::future is not valid"));
        }
        (void)Detail::AwaitPredicateOnVirtualClock(
            [&future] {
                return future.wait_for(std::chrono::nanoseconds::zero())
                       == std::future_status::ready;
            },
            options,
            true);
        return future.get();
    }

    template<typename T>
    T
    Await(std::future<T> &future, AsyncClock::duration timeout)
    {
        AsyncWaitOptions options;
        options.Timeout = timeout;
        return Await(future, options);
    }

    /// Awaits a `std::shared_future<T>` while stepping `VirtualClock` timers.
    template<typename T>
    decltype(auto)
    Await(const std::shared_future<T> &future,
          const AsyncWaitOptions &options = {})
    {
        if (!future.valid())
        {
            Detail::ThrowOrAbort(std::invalid_argument(
                "Await: std::shared_future is not valid"));
        }
        (void)Detail::AwaitPredicateOnVirtualClock(
            [&future] {
                return future.wait_for(std::chrono::nanoseconds::zero())
                       == std::future_status::ready;
            },
            options,
            true);
        return future.get();
    }

    template<typename T>
    decltype(auto)
    Await(const std::shared_future<T> &future, AsyncClock::duration timeout)
    {
        AsyncWaitOptions options;
        options.Timeout = timeout;
        return Await(future, options);
    }

    /// Awaits a `CallbackProbe` until it has been invoked at least
    /// `expectedCount` times, returning the recorded invocations.
    template<typename... Args>
    std::vector<CallbackRecord<Args...>>
    AwaitCalls(const CallbackProbe<Args...> &probe,
               std::size_t expectedCount,
               const AsyncWaitOptions &options = {})
    {
        (void)Detail::AwaitPredicateOnVirtualClock(
            [&probe, expectedCount] {
                return probe.CallCount() >= expectedCount;
            },
            options,
            false);
        return probe.Calls();
    }

    template<typename... Args>
    std::vector<CallbackRecord<Args...>>
    AwaitCalls(const CallbackProbe<Args...> &probe,
               std::size_t expectedCount,
               AsyncClock::duration timeout)
    {
        AsyncWaitOptions options;
        options.Timeout = timeout;
        return AwaitCalls(probe, expectedCount, options);
    }

    /// Awaits the first invocation of a `CallbackProbe`.
    template<typename... Args>
    CallbackRecord<Args...>
    Await(const CallbackProbe<Args...> &probe,
          const AsyncWaitOptions &options = {})
    {
        auto calls = AwaitCalls(probe, 1, options);
        return calls.front();
    }

    template<typename... Args>
    CallbackRecord<Args...>
    Await(const CallbackProbe<Args...> &probe, AsyncClock::duration timeout)
    {
        AsyncWaitOptions options;
        options.Timeout = timeout;
        return Await(probe, options);
    }

    namespace Detail
    {
        template<typename T>
        struct IsAsyncFuture: std::false_type
        {
        };

        template<typename T>
        struct IsAsyncFuture<AsyncFuture<T>>: std::true_type
        {
        };

        template<typename T>
        struct IsStdFuture: std::false_type
        {
        };

        template<typename T>
        struct IsStdFuture<std::future<T>>: std::true_type
        {
        };

        template<typename T>
        struct IsStdFuture<std::shared_future<T>>: std::true_type
        {
        };

        template<typename T>
        struct IsCallbackProbe: std::false_type
        {
        };

        template<typename... Args>
        struct IsCallbackProbe<CallbackProbe<Args...>>: std::true_type
        {
        };
    } // namespace Detail

    /// Advances `VirtualClock` by `duration` (checking after every due timer)
    /// and returns true if `target` (a predicate, `AsyncFuture<T>`,
    /// `std::future<T>`, `std::shared_future<T>`, or `CallbackProbe<Args...>`)
    /// never becomes ready throughout the entire interval.
    template<typename Target>
    [[nodiscard]] bool
    ExpectNeverReady(Target &&target,
                     AsyncClock::duration duration,
                     std::optional<AsyncClock::duration> step = std::nullopt,
                     std::size_t maxSteps = 100000)
    {
        using Bare = std::decay_t<Target>;
        if constexpr (Detail::IsAsyncFuture<Bare>::value)
        {
            return Detail::ExpectNeverReadyOnVirtualClock(
                [&target] {
                    return target.IsReady();
                },
                duration,
                step,
                maxSteps);
        }
        else if constexpr (Detail::IsStdFuture<Bare>::value)
        {
            return Detail::ExpectNeverReadyOnVirtualClock(
                [&target] {
                    return target.valid()
                           && target.wait_for(std::chrono::nanoseconds::zero())
                                  == std::future_status::ready;
                },
                duration,
                step,
                maxSteps);
        }
        else if constexpr (Detail::IsCallbackProbe<Bare>::value)
        {
            return Detail::ExpectNeverReadyOnVirtualClock(
                [&target] {
                    return target.WasCalled();
                },
                duration,
                step,
                maxSteps);
        }
        else
        {
            return Detail::ExpectNeverReadyOnVirtualClock(
                [&target]() -> bool {
                    return static_cast<bool>(target());
                },
                duration,
                step,
                maxSteps);
        }
    }

    namespace Detail
    {
        template<typename Target>
        void
        AwaitAnyTarget(Target &&target, AsyncClock::duration timeout)
        {
            using Bare = std::decay_t<Target>;
            if constexpr (IsAsyncFuture<Bare>::value || IsStdFuture<Bare>::value
                          || IsCallbackProbe<Bare>::value)
            {
                (void)Await(std::forward<Target>(target), timeout);
            }
            else
            {
                (void)AwaitUntil(std::forward<Target>(target), timeout);
            }
        }

        template<typename Target>
        void
        CheckAwaitMacro(const char *macroName,
                        const Catch::SourceLineInfo &line,
                        const char *expression,
                        Catch::ResultDisposition::Flags disposition,
                        Target &&target,
                        AsyncClock::duration timeout,
                        bool expectTimeout)
        {
            bool passed = false;
            std::string message;
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
            try
            {
                AwaitAnyTarget(std::forward<Target>(target), timeout);
                if (expectTimeout)
                {
                    passed = false;
                    message = "Expected async operation to time out after "
                              + FormatVirtualDuration(timeout)
                              + ", but it completed";
                }
                else
                {
                    passed = true;
                }
            }
            catch (const AsyncTimeoutError &error)
            {
                if (expectTimeout)
                {
                    passed = true;
                }
                else
                {
                    passed = false;
                    message = error.what();
                }
            }
            catch (const std::exception &error)
            {
                passed = false;
                message
                    = std::string("Async operation failed: ") + error.what();
            }
            catch (...)
            {
                passed = false;
                message = "Async operation failed with unknown exception";
            }
#else
            AwaitAnyTarget(std::forward<Target>(target), timeout);
            if (expectTimeout)
            {
                passed = false;
                message = "Expected async operation to time out after "
                          + FormatVirtualDuration(timeout)
                          + ", but it completed";
            }
            else
            {
                passed = true;
            }
#endif

            ReportAsyncAssertionResult(macroName,
                                       line,
                                       expression,
                                       disposition,
                                       passed,
                                       std::move(message));
        }
    } // namespace Detail
} // namespace Canonique::Catch3

#define CATCH3_AWAIT_REQUIRE(Target, Timeout)                                  \
    ::Canonique::Catch3::Detail::CheckAwaitMacro(                              \
        "CATCH3_AWAIT_REQUIRE",                                                \
        CATCH_INTERNAL_LINEINFO,                                               \
        #Target,                                                               \
        ::Catch::ResultDisposition::Normal,                                    \
        (Target),                                                              \
        (Timeout),                                                             \
        false)

#define CATCH3_AWAIT_CHECK(Target, Timeout)                                    \
    ::Canonique::Catch3::Detail::CheckAwaitMacro(                              \
        "CATCH3_AWAIT_CHECK",                                                  \
        CATCH_INTERNAL_LINEINFO,                                               \
        #Target,                                                               \
        ::Catch::ResultDisposition::ContinueOnFailure,                         \
        (Target),                                                              \
        (Timeout),                                                             \
        false)

#define CATCH3_AWAIT_TIMEOUT_REQUIRE(Target, Timeout)                          \
    ::Canonique::Catch3::Detail::CheckAwaitMacro(                              \
        "CATCH3_AWAIT_TIMEOUT_REQUIRE",                                        \
        CATCH_INTERNAL_LINEINFO,                                               \
        #Target,                                                               \
        ::Catch::ResultDisposition::Normal,                                    \
        (Target),                                                              \
        (Timeout),                                                             \
        true)

#define CATCH3_AWAIT_TIMEOUT_CHECK(Target, Timeout)                            \
    ::Canonique::Catch3::Detail::CheckAwaitMacro(                              \
        "CATCH3_AWAIT_TIMEOUT_CHECK",                                          \
        CATCH_INTERNAL_LINEINFO,                                               \
        #Target,                                                               \
        ::Catch::ResultDisposition::ContinueOnFailure,                         \
        (Target),                                                              \
        (Timeout),                                                             \
        true)
