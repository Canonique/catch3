// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// What the body of a benchmark measures with. The engine calls the body once
/// for each epoch, and the body calls measure() once. Everything the body does
/// outside measure() is not timed.

#include <Canonique/Catch3/Benchmark/Allocations.hpp>
#include <Canonique/Catch3/Benchmark/Clock.hpp>
#include <Canonique/Catch3/Benchmark/Counters.hpp>
#include <Canonique/Catch3/Benchmark/Optimizer.hpp>
#include <Progmasoft/Catch3/Internal/CompilerCapabilities.hpp>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <new>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace Canonique::Catch3
{
    class BenchMeter;

    namespace Detail
    {
        class BenchBarrier;
        class BenchFinish;

        /// What one thread measured in one epoch.
        struct BenchEpoch final
        {
            /// The timed loop ran to its end.
            bool measured = false;
            /// The body built its states ahead of the loop.
            bool batched = false;
            std::int64_t start = 0;
            std::int64_t end = 0;
            /// Only when allocations are tracked and can be counted.
            std::optional<AllocationCounts> allocations;
            CounterReadings counters;
        };

        /// What the engine gives a meter, and gets back from it.
        struct BenchContext final
        {
            BenchmarkClock *clock = nullptr;
            std::uint64_t iterations = 1;
            const std::vector<std::int64_t> *arguments = nullptr;
            std::size_t threadIndex = 0;
            std::size_t threadCount = 1;
            /// Null when nothing is counted.
            ThreadCounters *counters = nullptr;
            bool trackAllocations = false;
            /// Where the threads of a contention benchmark wait for each other;
            /// null without threads.
            BenchBarrier *barrier = nullptr;
            /// Where they wait for the last loop to end; null without threads.
            BenchFinish *finish = nullptr;
            /// Set when a thread failed before the start.
            const std::atomic<bool> *abandoned = nullptr;
            /// measure() was called.
            bool claimed = false;
            /// This thread was at the barrier.
            bool arrived = false;
            /// This thread was at the finish.
            bool finished = false;
            BenchEpoch epoch;
        };

        [[noreturn]] void
        ThrowBenchBatchTooLarge();

        /// Call `work` and make the compiler produce what it returns.
        template<typename Work, typename... Arguments>
        inline void
        InvokeAndKeep(Work &work, Arguments &...arguments)
        {
            if constexpr (std::is_void_v<
                              std::invoke_result_t<Work &, Arguments &...>>)
            {
                work(arguments...);
            }
            else
            {
                auto &&value = work(arguments...);
                DoNotOptimize(value);
            }
        }

        /// The teardown of a benchmark that has none.
        struct NoBenchTeardown final
        {
            template<typename State>
            void
            operator()(State & /*state*/) const noexcept
            {}
        };

        /// The states of one epoch, one for each iteration, in one block that
        /// is made before the loop and released after it. Every state that was
        /// built is torn down and destroyed, last first, also when something
        /// throws.
        template<typename State, typename Teardown>
        class BenchBatch final
        {
        public:
            static_assert(std::is_nothrow_destructible_v<State>,
                          "the state of an iteration must not throw when it "
                          "is destroyed");

            BenchBatch(std::uint64_t count, Teardown &teardown)
                : teardown_(&teardown)
            {
                if (count > SIZE_MAX / sizeof(State))
                {
                    ThrowBenchBatchTooLarge();
                }
                const std::size_t bytes
                    = static_cast<std::size_t>(count) * sizeof(State);
                if constexpr (kOverAligned)
                {
                    storage_
                        = ::operator new(bytes,
                                         std::align_val_t{ alignof(State) });
                }
                else
                {
                    storage_ = ::operator new(bytes);
                }
            }

            BenchBatch(const BenchBatch &) = delete;
            BenchBatch &
            operator=(const BenchBatch &) = delete;
            BenchBatch(BenchBatch &&) = delete;
            BenchBatch &
            operator=(BenchBatch &&) = delete;

            ~BenchBatch()
            {
                // States still set up are here because something threw. What
                // their teardown throws now gives way to that.
                static_cast<void>(TearDownPending());
                while (size_ > 0)
                {
                    --size_;
                    At(size_)->~State();
                }
                if constexpr (kOverAligned)
                {
                    ::operator delete(storage_,
                                      std::align_val_t{ alignof(State) });
                }
                else
                {
                    ::operator delete(storage_);
                }
            }

            /// Build the next state with `build`, which gets its address.
            template<typename Build>
            void
            Emplace(Build &build)
            {
                build(static_cast<void *>(Slot(size_)));
                ++size_;
                ++pending_;
            }

            /// The first of the states, once there is one.
            [[nodiscard]] State *
            Data() noexcept
            {
                return At(0);
            }

            /// Tear down every state. The first failure is thrown after the
            /// last state.
            void
            TearDown()
            {
                if (const std::exception_ptr failure = TearDownPending())
                {
                    std::rethrow_exception(failure);
                }
            }

        private:
            static constexpr bool kOverAligned
                = alignof(State) > __STDCPP_DEFAULT_NEW_ALIGNMENT__;
            static constexpr std::size_t kStateBytes = sizeof(State);

            [[nodiscard]] char *
            Slot(std::size_t index) noexcept
            {
                return static_cast<char *>(storage_) + index * kStateBytes;
            }

            [[nodiscard]] State *
            At(std::size_t index) noexcept
            {
                return std::launder(reinterpret_cast<State *>(Slot(index)));
            }

            [[nodiscard]] std::exception_ptr
            TearDownPending() noexcept
            {
                std::exception_ptr first;
                while (pending_ > 0)
                {
                    --pending_;
                    CATCH_TRY
                    {
                        (*teardown_)(*At(pending_));
                    }
                    CATCH_CATCH_ALL
                    {
                        if (!first)
                        {
                            first = std::current_exception();
                        }
                    }
                }
                return first;
            }

            Teardown *teardown_;
            void *storage_ = nullptr;
            std::size_t size_ = 0;
            std::size_t pending_ = 0;
        };

        template<typename Object, typename... Stored>
        class BenchConstructed;
    } // namespace Detail

    /// Measures the work of one epoch on one thread.
    class BenchMeter final
    {
    public:
        /// The engine makes meters.
        explicit BenchMeter(Detail::BenchContext &context) noexcept
            : context_(&context)
        {}

        BenchMeter(const BenchMeter &) = delete;
        BenchMeter &
        operator=(const BenchMeter &) = delete;
        BenchMeter(BenchMeter &&) = delete;
        BenchMeter &
        operator=(BenchMeter &&) = delete;
        ~BenchMeter() = default;

        /// How often measure() will run the work.
        [[nodiscard]] std::uint64_t
        iterations() const noexcept
        {
            return context_->iterations;
        }

        /// The number of this thread, from 0.
        [[nodiscard]] std::size_t
        threadIndex() const noexcept
        {
            return context_->threadIndex;
        }

        /// The threads that measure together; 1 without threads().
        [[nodiscard]] std::size_t
        threadCount() const noexcept
        {
            return context_->threadCount;
        }

        /// The parameters of this run, empty without any.
        [[nodiscard]] const std::vector<std::int64_t> &
        arguments() const noexcept
        {
            return *context_->arguments;
        }

        /// The parameter at `index`. Throws std::out_of_range beyond the last.
        [[nodiscard]] std::int64_t
        argument(std::size_t index = 0) const;

        /// Time `work` run iterations() times. What it returns is kept from the
        /// optimizer; a returned object is destroyed inside the timed loop.
        template<typename Work>
        void
        measure(Work &&work)
        {
            Claim();
            Time(
                [&work](std::uint64_t /*iteration*/) {
                    Detail::InvokeAndKeep(work);
                },
                nullptr);
        }

        /// Call `setup` once for each iteration, then time `work(state)` once
        /// on each of the states. The states are destroyed after the loop.
        template<typename Setup, typename Work>
        void
        measure(Setup &&setup, Work &&work)
        {
            Detail::NoBenchTeardown teardown;
            measure(setup, work, teardown);
        }

        /// As measure(setup, work), with `teardown(state)` called for each
        /// state after the loop and before it is destroyed.
        template<typename Setup, typename Work, typename Teardown>
        void
        measure(Setup &&setup, Work &&work, Teardown &&teardown)
        {
            using State = std::remove_cv_t<std::invoke_result_t<Setup &>>;
            static_assert(!std::is_void_v<State> && !std::is_reference_v<State>,
                          "setup() must return the state of one iteration by "
                          "value");
            auto build = [&setup](void *slot) {
                ::new (slot) State(setup());
            };
            MeasureBatch<State>(build, work, teardown);
        }

        /// One `Object` for each iteration, built before the loop from copies
        /// of `values`. Call measure() on the result:
        ///
        ///     meter.construct<std::vector<int>>(1000).measure(
        ///         [](std::vector<int> &values) { ... });
        template<typename Object, typename... Arguments>
        [[nodiscard]] Detail::BenchConstructed<Object,
                                               std::decay_t<Arguments>...>
        construct(Arguments &&...values);

    private:
        template<typename Object, typename... Stored>
        friend class Detail::BenchConstructed;

        /// Refuse a second measurement of one epoch.
        void
        Claim();

        /// Wait for the other threads and start the counters. False when there
        /// is nothing to measure because another thread failed.
        [[nodiscard]] bool
        Enter() noexcept;

        /// Stop the counters, record the times and wait for the other threads
        /// to end their loops.
        void
        Leave(std::int64_t start, std::int64_t end) noexcept;

        template<typename State,
                 typename Build,
                 typename Work,
                 typename Teardown>
        void
        MeasureBatch(Build &build, Work &work, Teardown &teardown)
        {
            Claim();
            context_->epoch.batched = true;
            Detail::BenchBatch<State, Teardown> batch(context_->iterations,
                                                      teardown);
            for (std::uint64_t index = 0; index < context_->iterations; ++index)
            {
                batch.Emplace(build);
            }
            State *const states = batch.Data();
            Time(
                [&work, states](std::uint64_t iteration) {
                    Detail::InvokeAndKeep(
                        work,
                        states[static_cast<std::size_t>(iteration)]);
                },
                states);
            batch.TearDown();
        }

        /// The timed loop. Between the two clock reads are the loop, `pass`
        /// and a barrier that emits no instruction, nothing else: waiting for
        /// threads, the counters and the allocation scope are outside of them,
        /// states are built before and released after, and `pass` is of the
        /// caller's own type, so nothing is allocated or called virtually.
        template<typename Pass>
        void
        Time(Pass &&pass, const void *states)
        {
            if (!Enter())
            {
                return;
            }
            std::optional<AllocationScope> scope;
            if (context_->trackAllocations)
            {
                scope.emplace();
            }
            BenchmarkClock &clock = *context_->clock;
            const std::uint64_t count = context_->iterations;

            const std::int64_t start = clock.Now();
            for (std::uint64_t iteration = 0; iteration < count; ++iteration)
            {
                Detail::KeepIteration(iteration);
                pass(iteration);
            }
            // Writes to the states or to other memory must not be dropped or
            // moved past the end.
            if (states != nullptr)
            {
                Detail::EscapeAddress(states);
            }
            else
            {
                ClobberMemory();
            }
            const std::int64_t end = clock.Now();

            if (scope)
            {
                context_->epoch.allocations = scope->Counts();
            }
            Leave(start, end);
        }

        Detail::BenchContext *context_;
    };

    namespace Detail
    {
        /// What BenchMeter::construct returns.
        template<typename Object, typename... Stored>
        class BenchConstructed final
        {
        public:
            template<typename... Arguments>
            explicit BenchConstructed(BenchMeter &meter,
                                      Arguments &&...arguments)
                : meter_(&meter)
                , arguments_(std::forward<Arguments>(arguments)...)
            {}

            /// Time `work(object)` once on each object.
            template<typename Work>
            void
            measure(Work &&work)
            {
                NoBenchTeardown teardown;
                measure(work, teardown);
            }

            /// As measure(work), with `teardown(object)` after the loop.
            template<typename Work, typename Teardown>
            void
            measure(Work &&work, Teardown &&teardown)
            {
                // Const, so that every object is built from the same values.
                auto build = [this](void *slot) {
                    std::apply(
                        [slot](const Stored &...stored) {
                            if constexpr (std::is_constructible_v<
                                              Object,
                                              const Stored &...>)
                            {
                                ::new (slot) Object(stored...);
                            }
                            else
                            {
                                ::new (slot) Object{ stored... };
                            }
                        },
                        arguments_);
                };
                meter_->template MeasureBatch<Object>(build, work, teardown);
            }

        private:
            BenchMeter *meter_;
            std::tuple<Stored...> arguments_;
        };
    } // namespace Detail

    template<typename Object, typename... Arguments>
    Detail::BenchConstructed<Object, std::decay_t<Arguments>...>
    BenchMeter::construct(Arguments &&...values)
    {
        return Detail::BenchConstructed<Object, std::decay_t<Arguments>...>(
            *this,
            std::forward<Arguments>(values)...);
    }
} // namespace Canonique::Catch3
