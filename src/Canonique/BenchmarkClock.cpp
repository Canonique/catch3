// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark/Clock.hpp>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace Canonique::Catch3
{
    namespace
    {
        [[nodiscard]] std::int64_t
        Smallest(const std::vector<std::int64_t> &values) noexcept
        {
            const auto found = std::min_element(values.begin(), values.end());
            return found == values.end() ? 0 : *found;
        }
    } // namespace

    BenchmarkClock::~BenchmarkClock() = default;

    std::int64_t
    SteadyBenchmarkClock::Now() noexcept
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    CorrectedTime
    CorrectForOverhead(std::int64_t elapsedNanoseconds,
                       std::uint64_t iterations,
                       const ClockCalibration &calibration) noexcept
    {
        CorrectedTime corrected;
        if (iterations == 0)
        {
            corrected.nanosecondsPerIteration
                = std::numeric_limits<double>::quiet_NaN();
            return corrected;
        }
        const auto passes = static_cast<double>(iterations);
        const double left = static_cast<double>(elapsedNanoseconds)
                            - calibration.measurementOverhead
                            - calibration.iterationOverhead * passes;
        corrected.belowResolution = left < calibration.resolution;
        if (!(left > 0.0))
        {
            corrected.withinOverhead = true;
            return corrected;
        }
        corrected.nanosecondsPerIteration = left / passes;
        return corrected;
    }

    namespace Detail
    {
        std::optional<ClockCalibration>
        FinishCalibration(BenchmarkClock &clock,
                          const ClockCalibrationOptions &options,
                          const std::vector<std::int64_t> &emptyMeasurements,
                          const std::vector<std::int64_t> &loopMeasurements)
        {
            std::vector<std::int64_t> steps;
            steps.reserve(options.samples);
            for (std::size_t sample = 0; sample < options.samples; ++sample)
            {
                const std::int64_t start = clock.Now();
                std::int64_t now = start;
                for (std::uint64_t read = 0;
                     read < options.maximumReads && now <= start;
                     ++read)
                {
                    now = clock.Now();
                }
                if (now <= start)
                {
                    return std::nullopt;
                }
                steps.push_back(now - start);
            }
            std::sort(steps.begin(), steps.end());

            ClockCalibration calibration;
            const std::size_t middle = steps.size() / 2U;
            calibration.resolution
                = steps.size() % 2U != 0U
                      ? static_cast<double>(steps[middle])
                      : 0.5 * static_cast<double>(steps[middle - 1U])
                            + 0.5 * static_cast<double>(steps[middle]);
            const std::int64_t empty
                = std::max<std::int64_t>(0, Smallest(emptyMeasurements));
            const std::int64_t loop
                = std::max<std::int64_t>(0, Smallest(loopMeasurements) - empty);
            calibration.measurementOverhead = static_cast<double>(empty);
            calibration.iterationOverhead
                = static_cast<double>(loop)
                  / static_cast<double>(options.loopIterations);
            return calibration;
        }
    } // namespace Detail
} // namespace Canonique::Catch3
