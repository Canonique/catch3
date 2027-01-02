// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Canonique/Catch3/Detail/AsyncCombinators.hpp>
#include <Progmasoft/Catch3/Internal/AssertionHandler.hpp>
#include <Progmasoft/Catch3/Internal/SourceLineInfo.hpp>
#include <Progmasoft/Catch3/VirtualClock.hpp>
#include <chrono>
#include <cstddef>
#include <exception>
#include <functional>
#include <future>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace Canonique::Catch3
{
    /// One recorded invocation of a `CallbackProbe`.
    template<typename... Args>
    struct CallbackRecord final
    {
        AsyncClock::time_point timestamp;
        std::tuple<std::decay_t<Args>...> arguments;

        template<std::size_t kIndex = 0>
        [[nodiscard]] const auto &
        Arg() const noexcept
        {
            return std::get<kIndex>(arguments);
        }
    };

    /// Zero-argument specialization of `CallbackRecord`.
    template<>
    struct CallbackRecord<> final
    {
        AsyncClock::time_point timestamp;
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
                std::scoped_lock<std::mutex> lock(state->mutex);
                if constexpr (sizeof...(Args) == 0)
                {
                    state->records.push_back(Record{ AsyncClock::now() });
                }
                else
                {
                    state->records.push_back(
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
            std::scoped_lock<std::mutex> lock(state_->mutex);
            return state_->records.size();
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
            std::scoped_lock<std::mutex> lock(state_->mutex);
            return state_->records;
        }

        [[nodiscard]] std::optional<Record>
        LastCall() const
        {
            std::scoped_lock<std::mutex> lock(state_->mutex);
            if (state_->records.empty())
            {
                return std::nullopt;
            }
            return state_->records.back();
        }

        void
        Reset()
        {
            std::scoped_lock<std::mutex> lock(state_->mutex);
            state_->records.clear();
        }

    private:
        struct Shared final
        {
            std::mutex mutex;
            std::vector<Record> records;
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
    /// `AsyncTimeoutError` after `options.timeout` of virtual time. Returns the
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
        options.timeout = timeout;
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
        options.timeout = timeout;
        return Await(future, options);
    }

    /// Awaits a `std::future<T>` while stepping `VirtualClock` timers within
    /// `options.timeout`, returning its value or throwing `AsyncTimeoutError`.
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
        options.timeout = timeout;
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
        options.timeout = timeout;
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
        options.timeout = timeout;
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
        options.timeout = timeout;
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
