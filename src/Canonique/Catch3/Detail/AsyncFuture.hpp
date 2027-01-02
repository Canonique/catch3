// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Canonique/Catch3/Detail/AsyncState.hpp>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace Canonique::Catch3
{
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
            if (state_ != nullptr)
            {
                return state_->Consume();
            }
            Detail::ThrowOrAbort(
                std::logic_error("AsyncFuture::Get: empty future"));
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
            if (state_ != nullptr)
            {
                state_->OnComplete(std::move(callback));
                return;
            }
            Detail::ThrowOrAbort(
                std::logic_error("AsyncFuture::OnComplete: empty future"));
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
                    next->TrySetException(source->StoredException());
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
            return next->Future();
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
            if (state_ != nullptr)
            {
                state_->Consume();
                return;
            }
            Detail::ThrowOrAbort(
                std::logic_error("AsyncFuture::Get: empty future"));
        }

        void
        OnComplete(std::function<void()> callback) const
        {
            if (state_ != nullptr)
            {
                state_->OnComplete(std::move(callback));
                return;
            }
            Detail::ThrowOrAbort(
                std::logic_error("AsyncFuture::OnComplete: empty future"));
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
                    next->TrySetException(source->StoredException());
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
            return next->Future();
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
        Future() const noexcept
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
        Future() const noexcept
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
} // namespace Canonique::Catch3
