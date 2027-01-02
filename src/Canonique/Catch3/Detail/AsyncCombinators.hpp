// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Canonique/Catch3/Detail/AsyncFuture.hpp>
#include <cstddef>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace Canonique::Catch3
{
    /// Creates an already-resolved `AsyncFuture<T>`.
    template<typename T>
    [[nodiscard]] AsyncFuture<std::decay_t<T>>
    MakeReadyFuture(T &&value)
    {
        AsyncPromise<std::decay_t<T>> promise;
        promise.SetValue(std::forward<T>(value));
        return promise.Future();
    }

    /// Creates an already-resolved `AsyncFuture<void>`.
    [[nodiscard]] inline AsyncFuture<void>
    MakeReadyFuture()
    {
        AsyncPromise<void> promise;
        promise.SetValue();
        return promise.Future();
    }

    /// Creates an already-failed `AsyncFuture<T>`.
    template<typename T>
    [[nodiscard]] AsyncFuture<T>
    MakeFailedFuture(std::exception_ptr exception)
    {
        AsyncPromise<T> promise;
        promise.SetException(std::move(exception));
        return promise.Future();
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
        return promise->Future();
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
            std::mutex mutex;
            std::size_t remaining = 0;
            std::vector<std::optional<T>> values;
            AsyncPromise<std::vector<T>> output;
        };
        auto join = std::make_shared<JoinState>();
        join->remaining = futures.size();
        join->values.resize(futures.size());

        for (std::size_t index = 0; index < futures.size(); ++index)
        {
            const auto &future = futures[index];
            future.OnComplete([join, future, index] {
                if (future.IsCancelled())
                {
                    join->output.Cancel();
                    return;
                }
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
                try
                {
                    auto value = future.Get();
                    std::vector<T> ready;
                    bool done = false;
                    {
                        std::scoped_lock<std::mutex> lock(join->mutex);
                        if (join->output.IsResolved())
                        {
                            return;
                        }
                        join->values[index].emplace(std::move(value));
                        if (--join->remaining == 0)
                        {
                            ready.reserve(join->values.size());
                            for (auto &slot : join->values)
                            {
                                ready.push_back(std::move(*slot));
                            }
                            done = true;
                        }
                    }
                    if (done)
                    {
                        join->output.TrySetValue(std::move(ready));
                    }
                }
                catch (...)
                {
                    join->output.TrySetException(std::current_exception());
                }
#else
                auto value = future.Get();
                std::vector<T> ready;
                bool done = false;
                {
                    std::scoped_lock<std::mutex> lock(join->mutex);
                    if (join->output.IsResolved())
                    {
                        return;
                    }
                    join->values[index].emplace(std::move(value));
                    if (--join->remaining == 0)
                    {
                        ready.reserve(join->values.size());
                        for (auto &slot : join->values)
                        {
                            ready.push_back(std::move(*slot));
                        }
                        done = true;
                    }
                }
                if (done)
                {
                    join->output.TrySetValue(std::move(ready));
                }
#endif
            });
        }
        return join->output.Future();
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
            std::mutex mutex;
            std::size_t remaining = 0;
            AsyncPromise<void> output;
        };
        auto join = std::make_shared<JoinState>();
        join->remaining = futures.size();

        for (const auto &future : futures)
        {
            future.OnComplete([join, future] {
                if (future.IsCancelled())
                {
                    join->output.Cancel();
                    return;
                }
#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
                try
                {
                    future.Get();
                    bool done = false;
                    {
                        std::scoped_lock<std::mutex> lock(join->mutex);
                        if (!join->output.IsResolved()
                            && --join->remaining == 0)
                        {
                            done = true;
                        }
                    }
                    if (done)
                    {
                        join->output.TrySetValue();
                    }
                }
                catch (...)
                {
                    join->output.TrySetException(std::current_exception());
                }
#else
                future.Get();
                bool done = false;
                {
                    std::scoped_lock<std::mutex> lock(join->mutex);
                    if (!join->output.IsResolved() && --join->remaining == 0)
                    {
                        done = true;
                    }
                }
                if (done)
                {
                    join->output.TrySetValue();
                }
#endif
            });
        }
        return join->output.Future();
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
        return output->Future();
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
        return output->Future();
    }
} // namespace Canonique::Catch3
