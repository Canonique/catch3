// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Canonique/Catch3/Benchmark/Stats.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <vector>

namespace Canonique::Catch3
{
    /// The growth curves a fit can choose from, from the slowest growing.
    enum class ComplexityClass : std::uint8_t
    {
        kConstant,
        kLogarithmic,
        kLinear,
        kLinearithmic,
        kQuadratic,
        kCubic,
    };

    inline constexpr std::size_t kComplexityClassCount = 6;

    /// "O(1)", "O(log N)", "O(N)", "O(N log N)", "O(N^2)" or "O(N^3)".
    [[nodiscard]] std::string_view
    ComplexityName(ComplexityClass complexity) noexcept;

    /// The curve itself at `size`, with logarithms to base 2. The logarithm of
    /// 0 counts as 0, as that of 1 is, so every curve is finite for every
    /// size.
    [[nodiscard]] double
    ComplexityCurve(ComplexityClass complexity, std::uint64_t size) noexcept;

    /// The least-squares fit of time = constant * curve(N). There is no
    /// additive term, so a fixed cost beside the growth shows as a poor fit at
    /// small sizes.
    struct ComplexityFit final
    {
        ComplexityClass complexity = ComplexityClass::kConstant;
        /// False when the curve is zero at every given size, as log N is when
        /// no size exceeds 1; the numbers are then NaN.
        bool fitted = false;
        double constant = std::numeric_limits<double>::quiet_NaN();
        /// 1 - residual sum of squares / total sum of squares. It is negative
        /// for a curve that fits worse than the mean, 0 for O(1), and NaN when
        /// all times are equal.
        double rSquared = std::numeric_limits<double>::quiet_NaN();
        /// Root mean square of the residuals, in the unit of the times.
        double rmsResidual = std::numeric_limits<double>::quiet_NaN();
    };

    /// All fits and the best one. A fit describes the measured sizes only: over
    /// a narrow range several curves match about equally well.
    struct ComplexityReport final
    {
        /// kTooFewSamples below 3 different sizes; kInvalidArgument when the
        /// two inputs differ in length.
        StatisticStatus status = StatisticStatus::kTooFewSamples;
        /// One per class, in the order of ComplexityClass.
        std::array<ComplexityFit, kComplexityClassCount> fits;
        /// The fit with the smallest RMS residual; of equals, the slower
        /// growing. Meaningful only when the status is kOk.
        ComplexityClass best = ComplexityClass::kConstant;
    };

    /// Fit every curve to `times[i]` measured at size `sizes[i]`. Sizes may
    /// repeat and need no order.
    [[nodiscard]] ComplexityReport
    FitComplexity(const std::vector<std::uint64_t> &sizes,
                  const std::vector<double> &times);
} // namespace Canonique::Catch3
