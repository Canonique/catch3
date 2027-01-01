// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// The options Bench and BenchGroup share, and the chain that sets them.

#include <Canonique/Catch3/Benchmark/Report.hpp>
#include <Canonique/Catch3/Benchmark/Stats.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <ratio>
#include <utility>
#include <vector>

namespace Canonique::Catch3
{
    namespace Detail
    {
        class BenchSystem;

        /// Everything the builders collect.
        struct BenchOptions final
        {
            std::optional<std::size_t> epochs;
            std::optional<std::uint64_t> iterations;
            std::optional<std::chrono::nanoseconds> epochTime;
            std::chrono::nanoseconds warmup{ 0 };
            std::chrono::nanoseconds minimumTime{ std::chrono::milliseconds(
                100) };
            std::chrono::nanoseconds maximumTime{ std::chrono::seconds(3) };
            double precision = 0.02;
            double confidence = 0.95;
            double threshold = 0.03;
            std::uint64_t seed = BootstrapOptions{}.seed;
            std::uint64_t maximumBatch = 4096;
            bool counters = true;
            bool trackAllocations = false;
            std::optional<std::uint64_t> bytesPerIteration;
            std::optional<std::uint64_t> itemsPerIteration;
            std::vector<std::vector<std::int64_t>> arguments;
            std::vector<std::size_t> threads;
            std::vector<BenchBudget> budgets;
            /// Whether the code chose the times, which decides who wins when
            /// they cross those of the command line or catch3.json.
            bool minimumTimeSet = false;
            bool maximumTimeSet = false;
        };

        /// What a builder starts from: the defaults, with what catch3.json
        /// says. The command line comes on top when a run starts. A null
        /// system means the real machine.
        [[nodiscard]] BenchOptions
        ConfiguredBenchOptions(const BenchSystem *system);

        // The setters that check their values. They throw
        // std::invalid_argument and then change nothing.
        void
        SetEpochs(BenchOptions &options, std::size_t count);
        void
        SetIterations(BenchOptions &options, std::uint64_t count);
        void
        SetEpochTime(BenchOptions &options, std::chrono::nanoseconds time);
        void
        SetWarmup(BenchOptions &options, std::chrono::nanoseconds time);
        void
        SetMinimumTime(BenchOptions &options, std::chrono::nanoseconds time);
        void
        SetMaximumTime(BenchOptions &options, std::chrono::nanoseconds time);
        void
        SetPrecision(BenchOptions &options, double fraction);
        void
        SetConfidence(BenchOptions &options, double level);
        void
        SetThreshold(BenchOptions &options, double fraction);
        void
        SetMaximumBatch(BenchOptions &options, std::uint64_t count);
        void
        AddRange(BenchOptions &options,
                 std::int64_t lowest,
                 std::int64_t highest,
                 std::int64_t multiplier);
        void
        AddDenseRange(BenchOptions &options,
                      std::int64_t lowest,
                      std::int64_t highest,
                      std::int64_t step);
        void
        AddArguments(BenchOptions &options,
                     const std::vector<std::int64_t> &arguments);
        void
        AddCartesian(BenchOptions &options,
                     const std::vector<std::vector<std::int64_t>> &axes);
        void
        AddThreads(BenchOptions &options,
                   const std::vector<std::size_t> &counts);
        void
        AddBudget(BenchOptions &options, const BenchBudget &budget);

        /// The options every builder shares.
        template<typename Derived>
        class BenchBuilder
        {
        public:
            /// Measure exactly `count` epochs of each candidate, whatever the
            /// time and precision.
            Derived &
            epochs(std::size_t count)
            {
                SetEpochs(options_, count);
                return Self();
            }

            /// Run the work `count` times in each epoch instead of finding out
            /// how often.
            Derived &
            iterations(std::uint64_t count)
            {
                SetIterations(options_, count);
                return Self();
            }

            /// How long an epoch should take; by default 1 ms, or 1000 steps
            /// of the clock when that is longer.
            Derived &
            epochTime(std::chrono::nanoseconds time)
            {
                SetEpochTime(options_, time);
                return Self();
            }

            /// Run without measuring for this long first; by default 0.
            Derived &
            warmup(std::chrono::nanoseconds time)
            {
                SetWarmup(options_, time);
                return Self();
            }

            /// Measure for at least this long; by default 100 ms.
            Derived &
            minTime(std::chrono::nanoseconds time)
            {
                SetMinimumTime(options_, time);
                return Self();
            }

            /// Begin no further round of epochs after this long, whatever the
            /// minimum time and the precision; by default 3 s.
            Derived &
            maxTime(std::chrono::nanoseconds time)
            {
                SetMaximumTime(options_, time);
                return Self();
            }

            /// Stop when the half-width of the interval of every median is
            /// below this share of it; by default 0.02. 0 asks for none.
            Derived &
            precision(double fraction)
            {
                SetPrecision(options_, fraction);
                return Self();
            }

            /// Coverage of the intervals; by default 0.95.
            Derived &
            confidence(double level)
            {
                SetConfidence(options_, level);
                return Self();
            }

            /// The smallest relative difference from the baseline that counts;
            /// by default 0.03.
            Derived &
            threshold(double fraction)
            {
                SetThreshold(options_, fraction);
                return Self();
            }

            /// The seed of the order of the epochs and of the bootstrap.
            Derived &
            seed(std::uint64_t value) noexcept
            {
                options_.seed = value;
                return Self();
            }

            /// The most iterations found for an epoch that builds its states
            /// ahead, which all exist at once; by default 4096. It does not
            /// limit iterations().
            Derived &
            maximumBatch(std::uint64_t count)
            {
                SetMaximumBatch(options_, count);
                return Self();
            }

            /// Whether to read the processor and system counters; by default
            /// yes.
            Derived &
            counters(bool enabled) noexcept
            {
                options_.counters = enabled;
                return Self();
            }

            /// Count the allocations of the timed loops. The program needs
            /// CATCH3_DEFINE_ALLOCATION_HOOKS().
            Derived &
            trackAllocations(bool enabled = true) noexcept
            {
                options_.trackAllocations = enabled;
                return Self();
            }

            /// The bytes one iteration processes, for a throughput.
            Derived &
            bytesPerIteration(std::uint64_t bytes) noexcept
            {
                options_.bytesPerIteration = bytes;
                return Self();
            }

            /// The items one iteration processes, for a throughput.
            Derived &
            itemsPerIteration(std::uint64_t items) noexcept
            {
                options_.itemsPerIteration = items;
                return Self();
            }

            /// Run with `lowest`, its products with the powers of `multiplier`
            /// below `highest`, and `highest`.
            Derived &
            range(std::int64_t lowest,
                  std::int64_t highest,
                  std::int64_t multiplier = 8)
            {
                AddRange(options_, lowest, highest, multiplier);
                return Self();
            }

            /// Run with every `step`th number from `lowest` up to `highest`.
            Derived &
            denseRange(std::int64_t lowest,
                       std::int64_t highest,
                       std::int64_t step = 1)
            {
                AddDenseRange(options_, lowest, highest, step);
                return Self();
            }

            /// Run with this one set of parameters.
            Derived &
            args(std::initializer_list<std::int64_t> arguments)
            {
                AddArguments(options_, arguments);
                return Self();
            }

            /// Run with every combination of one value of each axis.
            Derived &
            cartesian(const std::vector<std::vector<std::int64_t>> &axes)
            {
                AddCartesian(options_, axes);
                return Self();
            }

            /// Run on each of these numbers of threads, which start each loop
            /// together. The body is then called on all of them at once.
            Derived &
            threads(const std::vector<std::size_t> &counts)
            {
                AddThreads(options_, counts);
                return Self();
            }

            /// Fail unless no measured loop allocated.
            Derived &
            expectZeroAllocations(BenchLine line = BenchLine::Here())
            {
                AddBudget(options_,
                          { BenchBudgetKind::kZeroAllocations,
                            0.0,
                            BenchUnit::kIterations,
                            line });
                return Self();
            }

            /// Fail unless the median time of an iteration is at most `limit`.
            Derived &
            expectMaxLatency(std::chrono::duration<double, std::nano> limit,
                             BenchLine line = BenchLine::Here())
            {
                AddBudget(options_,
                          { BenchBudgetKind::kMaximumLatency,
                            limit.count(),
                            BenchUnit::kIterations,
                            line });
                return Self();
            }

            /// Fail unless at least `perSecond` iterations, bytes or items are
            /// processed in a second.
            Derived &
            expectMinThroughput(double perSecond,
                                BenchUnit unit = BenchUnit::kIterations,
                                BenchLine line = BenchLine::Here())
            {
                AddBudget(options_,
                          { BenchBudgetKind::kMinimumThroughput,
                            perSecond,
                            unit,
                            line });
                return Self();
            }

        protected:
            BenchOptions options_;
            BenchSystem *system_;

        private:
            friend Derived;

            explicit BenchBuilder(BenchSystem *system = nullptr)
                : options_(ConfiguredBenchOptions(system))
                , system_(system)
            {}

            BenchBuilder(BenchOptions options, BenchSystem *system)
                : options_(std::move(options))
                , system_(system)
            {}

            [[nodiscard]] Derived &
            Self() noexcept
            {
                return static_cast<Derived &>(*this);
            }
        };
    } // namespace Detail
} // namespace Canonique::Catch3
