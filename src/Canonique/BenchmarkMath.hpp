// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// Arithmetic shared by the translation units of the benchmark statistics. Not
// part of the interface.

#include <cstddef>
#include <vector>

namespace Canonique::Catch3::Detail
{
    /// Whether two samples are the same value. Ties are defined by exact
    /// equality, so no tolerance belongs here.
    [[nodiscard]] inline bool
    SameValue(double left, double right) noexcept
    {
        return !(left < right) && !(right < left);
    }

    [[nodiscard]] bool
    AllFinite(const std::vector<double> &values) noexcept;

    /// The power of two that brings every magnitude below 1. Sums and squares
    /// of values divided by it cannot overflow, and dividing by it is exact.
    [[nodiscard]] int
    ScaleExponent(const std::vector<double> &values) noexcept;

    /// The values divided by 2 to the power `exponent`, in the same order.
    [[nodiscard]] std::vector<double>
    ScaleDown(const std::vector<double> &values, int exponent);

    /// Multiply by 2 to the power `exponent`.
    [[nodiscard]] double
    ScaleUp(double value, int exponent) noexcept;

    /// Linear interpolation between order statistics (type 7) of a sorted,
    /// non-empty vector; `fraction` is in [0, 1].
    [[nodiscard]] double
    SortedQuantile(const std::vector<double> &sorted, double fraction) noexcept;

    /// Mean and variance (n - 1 in the denominator) of non-empty values that
    /// ScaleDown returned. Equal values give exactly that mean and 0.
    struct Moments final
    {
        double mean = 0.0;
        double variance = 0.0;
    };

    [[nodiscard]] Moments
    ComputeMoments(const std::vector<double> &values) noexcept;

    /// The cumulative distribution function of the standard normal.
    [[nodiscard]] double
    NormalCdf(double z) noexcept;

    /// The inverse of NormalCdf for a probability between 0 and 1, both
    /// excluded.
    [[nodiscard]] double
    NormalQuantile(double probability) noexcept;
} // namespace Canonique::Catch3::Detail
