// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark/Clock.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

using Canonique::Catch3::BenchmarkClock;
using Canonique::Catch3::CalibrateClock;
using Canonique::Catch3::ClockCalibration;
using Canonique::Catch3::ClockCalibrationOptions;
using Canonique::Catch3::CorrectForOverhead;
using Canonique::Catch3::SteadyBenchmarkClock;
using Canonique::Catch3::TimeIterations;

namespace
{
    /// Time that moves only as the script says: each read first advances it by
    /// the next increment, and by nothing once the script is over.
    class ScriptedClock final: public BenchmarkClock
    {
    public:
        explicit ScriptedClock(std::vector<std::int64_t> increments)
            : increments_(std::move(increments))
        {}

        std::int64_t
        Now() noexcept override
        {
            if (next_ < increments_.size())
            {
                time_ += increments_[next_++];
            }
            return time_;
        }

        void
        Advance(std::int64_t nanoseconds) noexcept
        {
            time_ += nanoseconds;
        }

    private:
        std::vector<std::int64_t> increments_;
        std::size_t next_ = 0;
        std::int64_t time_ = 1000;
    };
} // namespace

TEST_CASE("TimeIterations runs the work as often as asked",
          "[canonique][benchmark][clock]")
{
    ScriptedClock clock({});
    int calls = 0;

    const auto elapsed = TimeIterations(clock, 25, [&] {
        ++calls;
        clock.Advance(4);
    });

    CHECK(calls == 25);
    CHECK(elapsed == 100);
    CHECK(TimeIterations(clock,
                         0,
                         [&] {
                             ++calls;
                         })
          == 0);
    CHECK(calls == 25);
}

TEST_CASE("Clock calibration takes the smallest costs and the median step",
          "[canonique][benchmark][clock]")
{
    ClockCalibrationOptions options;
    options.samples = 3;
    options.loopIterations = 100;
    // Three rounds of an empty measurement and a loop, two reads each, then
    // three waits for the clock to advance.
    ScriptedClock clock({
        0, 30, 0,  530, // empty 30, loop 530
        0, 20, 0,  720, // empty 20, loop 720
        0, 50, 0,  620, // empty 50, loop 620
        0, 0,  0,  15,  // step 15
        0, 90,          // step 90
        0, 0,  40,      // step 40
    });

    const auto calibration = CalibrateClock(clock, options);

    REQUIRE(calibration.has_value());
    CHECK(calibration->measurementOverhead == 20.0);
    // The smallest loop, 530, without the smallest empty measurement, over
    // 100 passes.
    CHECK(calibration->iterationOverhead == 5.1);
    CHECK(calibration->resolution == 40.0);
}

TEST_CASE("Clock calibration averages the two middle steps",
          "[canonique][benchmark][clock]")
{
    ClockCalibrationOptions options;
    options.samples = 2;
    options.loopIterations = 1;
    ScriptedClock clock({ 0, 0, 0, 0, 0, 0, 0, 0, 0, 10, 0, 20 });

    const auto calibration = CalibrateClock(clock, options);

    REQUIRE(calibration.has_value());
    CHECK(calibration->resolution == 15.0);
    CHECK(calibration->measurementOverhead == 0.0);
    CHECK(calibration->iterationOverhead == 0.0);
}

TEST_CASE("Clock calibration refuses a stopped clock and empty options",
          "[canonique][benchmark][clock]")
{
    ScriptedClock stopped({});
    ClockCalibrationOptions options;
    options.samples = 2;
    options.loopIterations = 3;
    options.maximumReads = 50;

    CHECK_FALSE(CalibrateClock(stopped, options).has_value());

    options.maximumReads = 0;
    CHECK_FALSE(CalibrateClock(stopped, options).has_value());
    options.maximumReads = 50;
    options.samples = 0;
    CHECK_FALSE(CalibrateClock(stopped, options).has_value());
    options.samples = 2;
    options.loopIterations = 0;
    CHECK_FALSE(CalibrateClock(stopped, options).has_value());
}

TEST_CASE("Correcting for overhead says when nothing is left",
          "[canonique][benchmark][clock]")
{
    ClockCalibration calibration;
    calibration.resolution = 100.0;
    calibration.measurementOverhead = 30.0;
    calibration.iterationOverhead = 0.5;

    // 1080 - 30 - 0.5 * 100 = 1000, over 100 iterations.
    const auto clear = CorrectForOverhead(1080, 100, calibration);
    CHECK(clear.nanosecondsPerIteration == 10.0);
    CHECK_FALSE(clear.withinOverhead);
    CHECK_FALSE(clear.belowResolution);

    const auto coarse = CorrectForOverhead(130, 100, calibration);
    CHECK(coarse.nanosecondsPerIteration == 0.5);
    CHECK_FALSE(coarse.withinOverhead);
    CHECK(coarse.belowResolution);

    const auto nothing = CorrectForOverhead(80, 100, calibration);
    CHECK(nothing.nanosecondsPerIteration == 0.0);
    CHECK(nothing.withinOverhead);
    CHECK(nothing.belowResolution);

    const auto none = CorrectForOverhead(80, 0, calibration);
    CHECK(std::isnan(none.nanosecondsPerIteration));
}

TEST_CASE("The steady clock does not go back", "[canonique][benchmark][clock]")
{
    SteadyBenchmarkClock clock;
    std::int64_t previous = clock.Now();

    for (int read = 0; read < 1000; ++read)
    {
        const std::int64_t now = clock.Now();
        REQUIRE(now >= previous);
        previous = now;
    }
}
