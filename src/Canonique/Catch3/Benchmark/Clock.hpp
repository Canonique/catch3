// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Canonique/Catch3/Benchmark/Optimizer.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace Canonique::Catch3
{
    /// Source of monotonic time for measurements. Tests provide their own, so
    /// that nothing they check depends on real time.
    class BenchmarkClock
    {
    public:
        BenchmarkClock() = default;
        BenchmarkClock(const BenchmarkClock &) = default;
        BenchmarkClock(BenchmarkClock &&) = default;
        BenchmarkClock &
        operator=(const BenchmarkClock &) = default;
        BenchmarkClock &
        operator=(BenchmarkClock &&) = default;
        virtual ~BenchmarkClock();

        /// Nanoseconds since an arbitrary, fixed point. Never goes back.
        [[nodiscard]] virtual std::int64_t
        Now() noexcept = 0;
    };

    /// `std::chrono::steady_clock` as a BenchmarkClock.
    class SteadyBenchmarkClock final: public BenchmarkClock
    {
    public:
        [[nodiscard]] std::int64_t
        Now() noexcept override;
    };

    /// Run `work` `iterations` times and return the nanoseconds that took,
    /// including the two clock reads and the loop. `work` must pass what it
    /// computes to DoNotOptimize, or the compiler may remove it.
    template<typename Work>
    [[nodiscard]] std::int64_t
    TimeIterations(BenchmarkClock &clock, std::uint64_t iterations, Work &&work)
    {
        const std::int64_t start = clock.Now();
        for (std::uint64_t iteration = 0; iteration < iterations; ++iteration)
        {
            Detail::KeepIteration(iteration);
            work();
        }
        return clock.Now() - start;
    }

    /// How long CalibrateClock measures.
    struct ClockCalibrationOptions final
    {
        /// Measurements behind each of the three results; at least 1.
        std::size_t samples = 100;
        /// Passes of the empty loop in one measurement; at least 1.
        std::uint64_t loopIterations = 100000;
        /// Reads to wait for the clock to advance before giving up.
        std::uint64_t maximumReads = 10000000;
    };

    /// What a clock can resolve and what measuring with it costs, all in
    /// nanoseconds. The costs are the smallest ones seen, so subtracting them
    /// never removes more than a measurement can have spent on them.
    struct ClockCalibration final
    {
        /// The median step the clock was seen to advance by: its tick, or the
        /// cost of reading it when that is longer.
        double resolution = 0.0;
        /// The time a measurement of no iterations reports.
        double measurementOverhead = 0.0;
        /// The time one pass of the empty measuring loop adds.
        double iterationOverhead = 0.0;
    };

    /// A measurement with the calibrated costs taken off.
    struct CorrectedTime final
    {
        /// Nanoseconds for one iteration; zero when the measurement did not
        /// exceed the costs, and NaN for no iterations.
        double nanosecondsPerIteration = 0.0;
        /// The measurement did not exceed the calibrated costs, so the work
        /// is too cheap to be told apart from the empty loop.
        bool withinOverhead = false;
        /// What is left after the costs is shorter than one step of the
        /// clock, so the number says little: measure more iterations.
        bool belowResolution = false;
    };

    /// Take the calibrated costs off the `elapsedNanoseconds` that
    /// TimeIterations returned for `iterations` passes.
    [[nodiscard]] CorrectedTime
    CorrectForOverhead(std::int64_t elapsedNanoseconds,
                       std::uint64_t iterations,
                       const ClockCalibration &calibration) noexcept;

    namespace Detail
    {
        [[nodiscard]] std::optional<ClockCalibration>
        FinishCalibration(BenchmarkClock &clock,
                          const ClockCalibrationOptions &options,
                          const std::vector<std::int64_t> &emptyMeasurements,
                          const std::vector<std::int64_t> &loopMeasurements);
    } // namespace Detail

    /// Measure the resolution of `clock` and the cost of an empty measuring
    /// loop. The loop is compiled where this is called, with the same settings
    /// as the loops it stands for.
    /// @return Nothing when the options ask for no samples or no iterations,
    ///         or when the clock does not advance within `maximumReads`.
    [[nodiscard]] inline std::optional<ClockCalibration>
    CalibrateClock(BenchmarkClock &clock,
                   const ClockCalibrationOptions &options = {})
    {
        if (options.samples == 0 || options.loopIterations == 0)
        {
            return std::nullopt;
        }
        std::vector<std::int64_t> empty;
        std::vector<std::int64_t> loops;
        empty.reserve(options.samples);
        loops.reserve(options.samples);
        const auto nothing = [] {
        };
        for (std::size_t sample = 0; sample < options.samples; ++sample)
        {
            empty.push_back(TimeIterations(clock, 0, nothing));
            loops.push_back(
                TimeIterations(clock, options.loopIterations, nothing));
        }
        return Detail::FinishCalibration(clock, options, empty, loops);
    }
} // namespace Canonique::Catch3
