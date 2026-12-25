// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Matchers/Matchers.hpp>
#include <cstdint>
#include <string>

namespace Catch::Matchers
{
    class WithinAbsMatcher final: public MatcherBase<double>
    {
    public:
        WithinAbsMatcher(double target, double margin);

        bool
        match(const double &value) const override;

    private:
        std::string
        describe() const override;

        double target_;
        double margin_;
    };

    /// Counts the steps in float for a float target.
    class WithinUlpsMatcher final: public MatcherBase<double>
    {
    public:
        WithinUlpsMatcher(double target, std::uint64_t ulps);
        WithinUlpsMatcher(float target, std::uint64_t ulps);

        bool
        match(const double &value) const override;

    private:
        std::string
        describe() const override;

        double target_;
        std::uint64_t ulps_;
        bool isFloat_;
    };

    class WithinRelMatcher final: public MatcherBase<double>
    {
    public:
        WithinRelMatcher(double target, double epsilon);

        bool
        match(const double &value) const override;

    private:
        std::string
        describe() const override;

        double target_;
        double epsilon_;
    };

    class IsNaNMatcher final: public MatcherBase<double>
    {
    public:
        bool
        match(const double &value) const override;

    private:
        std::string
        describe() const override;
    };

    [[nodiscard]] WithinAbsMatcher
    WithinAbs(double target, double margin);

    [[nodiscard]] WithinUlpsMatcher
    WithinULP(double target, std::uint64_t maxUlpDiff);
    [[nodiscard]] WithinUlpsMatcher
    WithinULP(float target, std::uint64_t maxUlpDiff);

    [[nodiscard]] WithinRelMatcher
    WithinRel(double target, double epsilon);
    [[nodiscard]] WithinRelMatcher
    WithinRel(float target, float epsilon);
    /// Takes 100 machine epsilons of the type of the target.
    [[nodiscard]] WithinRelMatcher
    WithinRel(double target);
    [[nodiscard]] WithinRelMatcher
    WithinRel(float target);

    [[nodiscard]] IsNaNMatcher
    IsNaN();
} // namespace Catch::Matchers
