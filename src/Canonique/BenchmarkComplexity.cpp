// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Benchmark/Complexity.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "BenchmarkMath.hpp"

namespace Canonique::Catch3
{
    namespace
    {
        constexpr std::size_t kMinimumSizes = 3;

        /// Residuals closer than this, relative to the largest time, are the
        /// same: what is left is rounding.
        constexpr double kRoundingNoise = 1e-12;

        /// Fit one curve to times that ScaleDown returned, with their total
        /// sum of squares. The numbers of the result are in that scale.
        [[nodiscard]] ComplexityFit
        FitOne(ComplexityClass complexity,
               const std::vector<std::uint64_t> &sizes,
               const std::vector<double> &times,
               double totalSquares)
        {
            ComplexityFit fit;
            fit.complexity = complexity;
            std::vector<double> curve;
            curve.reserve(sizes.size());
            double largest = 0.0;
            for (const std::uint64_t size : sizes)
            {
                curve.push_back(ComplexityCurve(complexity, size));
                largest = std::max(largest, curve.back());
            }
            if (!(largest > 0.0))
            {
                return fit;
            }
            double products = 0.0;
            double squares = 0.0;
            for (std::size_t index = 0; index < times.size(); ++index)
            {
                curve[index] /= largest;
                products += curve[index] * times[index];
                squares += curve[index] * curve[index];
            }
            const double constant = products / squares;
            double residualSquares = 0.0;
            for (std::size_t index = 0; index < times.size(); ++index)
            {
                const double residual = times[index] - constant * curve[index];
                residualSquares += residual * residual;
            }
            fit.fitted = true;
            fit.constant = constant / largest;
            fit.rmsResidual = std::sqrt(residualSquares
                                        / static_cast<double>(times.size()));
            if (totalSquares > 0.0)
            {
                fit.rSquared = 1.0 - residualSquares / totalSquares;
            }
            return fit;
        }
    } // namespace

    std::string_view
    ComplexityName(ComplexityClass complexity) noexcept
    {
        switch (complexity)
        {
            case ComplexityClass::kConstant:
                return "O(1)";
            case ComplexityClass::kLogarithmic:
                return "O(log N)";
            case ComplexityClass::kLinear:
                return "O(N)";
            case ComplexityClass::kLinearithmic:
                return "O(N log N)";
            case ComplexityClass::kQuadratic:
                return "O(N^2)";
            case ComplexityClass::kCubic:
                return "O(N^3)";
        }
        return "unknown";
    }

    double
    ComplexityCurve(ComplexityClass complexity, std::uint64_t size) noexcept
    {
        const auto n = static_cast<double>(size);
        const double logarithm = size > 1U ? std::log2(n) : 0.0;
        switch (complexity)
        {
            case ComplexityClass::kConstant:
                return 1.0;
            case ComplexityClass::kLogarithmic:
                return logarithm;
            case ComplexityClass::kLinear:
                return n;
            case ComplexityClass::kLinearithmic:
                return n * logarithm;
            case ComplexityClass::kQuadratic:
                return n * n;
            case ComplexityClass::kCubic:
                return n * n * n;
        }
        return 0.0;
    }

    ComplexityReport
    FitComplexity(const std::vector<std::uint64_t> &sizes,
                  const std::vector<double> &times)
    {
        ComplexityReport report;
        for (std::size_t index = 0; index < report.fits.size(); ++index)
        {
            report.fits[index].complexity = static_cast<ComplexityClass>(index);
        }
        if (sizes.size() != times.size())
        {
            report.status = StatisticStatus::kInvalidArgument;
            return report;
        }
        if (!Detail::AllFinite(times))
        {
            report.status = StatisticStatus::kNonFiniteInput;
            return report;
        }
        std::vector<std::uint64_t> distinct = sizes;
        std::sort(distinct.begin(), distinct.end());
        distinct.erase(std::unique(distinct.begin(), distinct.end()),
                       distinct.end());
        if (distinct.size() < kMinimumSizes)
        {
            return report;
        }
        const int exponent = Detail::ScaleExponent(times);
        const std::vector<double> scaled = Detail::ScaleDown(times, exponent);
        const double totalSquares = Detail::ComputeMoments(scaled).variance
                                    * static_cast<double>(scaled.size() - 1U);

        report.status = StatisticStatus::kOk;
        double smallest = 0.0;
        for (ComplexityFit &fit : report.fits)
        {
            fit = FitOne(fit.complexity, sizes, scaled, totalSquares);
            if (!fit.fitted)
            {
                continue;
            }
            // O(1) comes first and always fits.
            if (fit.complexity == ComplexityClass::kConstant
                || fit.rmsResidual < smallest - kRoundingNoise)
            {
                smallest = fit.rmsResidual;
                report.best = fit.complexity;
            }
            fit.constant = Detail::ScaleUp(fit.constant, exponent);
            fit.rmsResidual = Detail::ScaleUp(fit.rmsResidual, exponent);
        }
        return report;
    }
} // namespace Canonique::Catch3
