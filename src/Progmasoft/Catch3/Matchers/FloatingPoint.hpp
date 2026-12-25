// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Matchers/Matchers.hpp>

#include <cstdint>
#include <string>

namespace Catch::Matchers
{
    namespace Detail
    {
        enum class FloatingPointKind : std::uint8_t;
    } // namespace Detail

    /// Matches floating-point values within an absolute tolerance of a target.
    class WithinAbsMatcher final: public MatcherBase<double>
    {
        double target_;
        double margin_;

    public:
        WithinAbsMatcher(double target, double margin);

        [[nodiscard]] bool
        match(double const &candidate) const override;

        [[nodiscard]] std::string
        describe() const override;
    };

    /// Matches floating-point values within a given number of ULPs of a target.
    class WithinUlpsMatcher final: public MatcherBase<double>
    {
        double target_;
        std::uint64_t maxUlps_;
        Detail::FloatingPointKind kind_;

    public:
        WithinUlpsMatcher(double target,
                          std::uint64_t ulps,
                          Detail::FloatingPointKind baseType);

        [[nodiscard]] bool
        match(double const &candidate) const override;

        [[nodiscard]] std::string
        describe() const override;
    };

    /// Matches floating-point values within a relative tolerance of a target.
    class WithinRelMatcher final: public MatcherBase<double>
    {
        double target_;
        double epsilon_;

    public:
        WithinRelMatcher(double target, double epsilon);

        [[nodiscard]] bool
        match(double const &candidate) const override;

        [[nodiscard]] std::string
        describe() const override;
    };

    /// Matches floating-point NaN values.
    class IsNaNMatcher final: public MatcherBase<double>
    {
    public:
        IsNaNMatcher() = default;

        [[nodiscard]] bool
        match(double const &candidate) const override;

        [[nodiscard]] std::string
        describe() const override;
    };

    [[nodiscard]] WithinAbsMatcher
    WithinAbs(double target, double margin);

    [[nodiscard]] WithinUlpsMatcher
    WithinULP(double target, std::uint64_t maxUlpDiff);

    [[nodiscard]] WithinUlpsMatcher
    WithinULP(float target, std::uint64_t maxUlpDiff);

    [[nodiscard]] WithinRelMatcher
    WithinRel(double target, double eps);

    [[nodiscard]] WithinRelMatcher
    WithinRel(double target);

    [[nodiscard]] WithinRelMatcher
    WithinRel(float target, float eps);

    [[nodiscard]] WithinRelMatcher
    WithinRel(float target);

    [[nodiscard]] IsNaNMatcher
    IsNaN();
} // namespace Catch::Matchers
