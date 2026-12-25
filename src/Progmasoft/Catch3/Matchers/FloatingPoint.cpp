// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Progmasoft/Catch3/Internal/Enforce.hpp>
#include <Progmasoft/Catch3/Internal/FloatingPointHelpers.hpp>
#include <Progmasoft/Catch3/Internal/Polyfills.hpp>
#include <Progmasoft/Catch3/Matchers/FloatingPoint.hpp>
#include <Progmasoft/Catch3/ToString.hpp>
#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>

namespace Catch::Matchers
{
    namespace
    {
        /// Holds for equal infinities too, unlike a test of the difference.
        [[nodiscard]] bool
        Within(double value, double target, double margin)
        {
            return value + margin >= target && target + margin >= value;
        }

        template<typename Float>
        [[nodiscard]] bool
        WithinSteps(Float value, Float target, std::uint64_t steps)
        {
            return !::Catch::isnan(value) && !::Catch::isnan(target)
                   && ::Catch::ulpDistance(value, target) <= steps;
        }

        template<typename Float>
        [[nodiscard]] Float
        Stepped(Float from, Float towards, std::uint64_t steps)
        {
            if (::Catch::isnan(from))
            {
                return from;
            }
            for (std::uint64_t step = 0;
                 step < steps && !::Catch::Detail::directCompare(from, towards);
                 ++step)
            {
                from = ::Catch::nextafter(from, towards);
            }
            return from;
        }

        template<typename Float>
        [[nodiscard]] std::string
        DescribeSteps(Float target, std::uint64_t steps, const char *suffix)
        {
            constexpr auto kInfinity = std::numeric_limits<Float>::infinity();
            std::ostringstream text;
            text << "is within " << steps << " ULPs of " << std::scientific
                 << std::setprecision(std::numeric_limits<Float>::max_digits10
                                      - 1)
                 << target << suffix << " (["
                 << Stepped(target, -kInfinity, steps) << ", "
                 << Stepped(target, kInfinity, steps) << "])";
            return text.str();
        }

        template<typename Float>
        [[nodiscard]] double
        DefaultEpsilon()
        {
            return static_cast<double>(std::numeric_limits<Float>::epsilon()
                                       * 100);
        }
    } // namespace

    WithinAbsMatcher::WithinAbsMatcher(double target, double margin)
        : target_(target)
        , margin_(margin)
    {
        CATCH_ENFORCE(margin >= 0,
                      "Invalid margin: " << margin
                                         << ". Margin has to be non-negative.");
    }

    bool
    WithinAbsMatcher::match(const double &value) const
    {
        return Within(value, target_, margin_);
    }

    std::string
    WithinAbsMatcher::describe() const
    {
        return "is within " + ::Catch::Detail::stringify(margin_) + " of "
               + ::Catch::Detail::stringify(target_);
    }

    WithinUlpsMatcher::WithinUlpsMatcher(double target, std::uint64_t ulps)
        : target_(target)
        , ulps_(ulps)
        , isFloat_(false)
    {}

    WithinUlpsMatcher::WithinUlpsMatcher(float target, std::uint64_t ulps)
        : target_(static_cast<double>(target))
        , ulps_(ulps)
        , isFloat_(true)
    {
        CATCH_ENFORCE(ulps < std::numeric_limits<std::uint32_t>::max(),
                      "Provided ULP is impossibly large for a float "
                      "comparison.");
    }

    bool
    WithinUlpsMatcher::match(const double &value) const
    {
        if (isFloat_)
        {
            return WithinSteps(static_cast<float>(value),
                               static_cast<float>(target_),
                               ulps_);
        }
        return WithinSteps(value, target_, ulps_);
    }

    std::string
    WithinUlpsMatcher::describe() const
    {
        if (isFloat_)
        {
            return DescribeSteps(static_cast<float>(target_), ulps_, "f");
        }
        return DescribeSteps(target_, ulps_, "");
    }

    WithinRelMatcher::WithinRelMatcher(double target, double epsilon)
        : target_(target)
        , epsilon_(epsilon)
    {
        CATCH_ENFORCE(epsilon >= 0,
                      "Relative comparison with epsilon <  0 does not make "
                      "sense.");
        CATCH_ENFORCE(epsilon < 1,
                      "Relative comparison with epsilon >= 1 does not make "
                      "sense.");
    }

    bool
    WithinRelMatcher::match(const double &value) const
    {
        const double margin
            = epsilon_ * std::fmax(std::fabs(value), std::fabs(target_));
        if (std::isinf(margin))
        {
            return ::Catch::Detail::directCompare(value, target_);
        }
        return Within(value, target_, margin);
    }

    std::string
    WithinRelMatcher::describe() const
    {
        std::ostringstream percent;
        percent << epsilon_ * 100.;
        return "and " + ::Catch::Detail::stringify(target_) + " are within "
               + percent.str() + "% of each other";
    }

    bool
    IsNaNMatcher::match(const double &value) const
    {
        return ::Catch::isnan(value);
    }

    std::string
    IsNaNMatcher::describe() const
    {
        return "is NaN";
    }

    WithinAbsMatcher
    WithinAbs(double target, double margin)
    {
        return { target, margin };
    }

    WithinUlpsMatcher
    WithinULP(double target, std::uint64_t maxUlpDiff)
    {
        return { target, maxUlpDiff };
    }

    WithinUlpsMatcher
    WithinULP(float target, std::uint64_t maxUlpDiff)
    {
        return { target, maxUlpDiff };
    }

    WithinRelMatcher
    WithinRel(double target, double epsilon)
    {
        return { target, epsilon };
    }

    WithinRelMatcher
    WithinRel(float target, float epsilon)
    {
        return { static_cast<double>(target), static_cast<double>(epsilon) };
    }

    WithinRelMatcher
    WithinRel(double target)
    {
        return { target, DefaultEpsilon<double>() };
    }

    WithinRelMatcher
    WithinRel(float target)
    {
        return { static_cast<double>(target), DefaultEpsilon<float>() };
    }

    IsNaNMatcher
    IsNaN()
    {
        return {};
    }
} // namespace Catch::Matchers
