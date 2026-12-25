// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Progmasoft/Catch3/Internal/Enforce.hpp>
#include <Progmasoft/Catch3/Internal/FloatingPointHelpers.hpp>
#include <Progmasoft/Catch3/Internal/Polyfills.hpp>
#include <Progmasoft/Catch3/Internal/ReusableStringStream.hpp>
#include <Progmasoft/Catch3/Matchers/FloatingPoint.hpp>
#include <Progmasoft/Catch3/ToString.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <sstream>

namespace Catch::Matchers
{
    namespace Detail
    {
        enum class FloatingPointKind : std::uint8_t
        {
            Float,
            Double
        };
    } // namespace Detail

    namespace
    {
        [[nodiscard]] bool
        WithinMargin(double left, double right, double margin) noexcept
        {
            // Compare via addition rather than subtraction so infinities work.
            return (left + margin >= right) && (right + margin >= left);
        }

        template <typename Real>
        [[nodiscard]] bool
        WithinUlpBound(Real left, Real right, std::uint64_t limit) noexcept
        {
            if (Catch::isnan(left) || Catch::isnan(right))
            {
                return false;
            }
            return Catch::ulpDistance(left, right) <= limit;
        }

        template <typename Real>
        [[nodiscard]] Real
        AdvanceUlps(Real origin, Real toward, std::uint64_t steps) noexcept
        {
            Real current = origin;
            for (std::uint64_t count = 0; count < steps; ++count)
            {
                current = Catch::nextafter(current, toward);
            }
            return current;
        }

        template <typename Real>
        void
        FormatScientific(std::ostream &out, Real value)
        {
            out << std::scientific
                << std::setprecision(std::numeric_limits<Real>::max_digits10
                                     - 1)
                << value;
        }

        template <typename Real>
        void
        AppendUlpInterval(std::ostream &out,
                          Real center,
                          std::uint64_t ulps,
                          bool withFloatSuffix)
        {
            FormatScientific(out, center);
            if (withFloatSuffix)
            {
                out << 'f';
            }
            const Real inf = std::numeric_limits<Real>::infinity();
            out << " ([";
            FormatScientific(out, AdvanceUlps(center, -inf, ulps));
            out << ", ";
            FormatScientific(out, AdvanceUlps(center, inf, ulps));
            out << "])";
        }
    } // namespace

    WithinAbsMatcher::WithinAbsMatcher(double target, double margin)
        : target_(target)
        , margin_(margin)
    {
        CATCH_ENFORCE(margin_ >= 0.0,
                      "Invalid margin: " << margin_ << '.'
                                         << " Margin has to be non-negative.");
    }

    bool
    WithinAbsMatcher::match(double const &candidate) const
    {
        return WithinMargin(candidate, target_, margin_);
    }

    std::string
    WithinAbsMatcher::describe() const
    {
        return "is within " + Catch::Detail::stringify(margin_) + " of "
               + Catch::Detail::stringify(target_);
    }

    WithinUlpsMatcher::WithinUlpsMatcher(double target,
                                         std::uint64_t ulps,
                                         Detail::FloatingPointKind baseType)
        : target_(target)
        , maxUlps_(ulps)
        , kind_(baseType)
    {
        CATCH_ENFORCE(
            kind_ == Detail::FloatingPointKind::Double
                || maxUlps_ < (std::numeric_limits<std::uint32_t>::max)(),
            "Provided ULP is impossibly large for a float comparison.");
        CATCH_ENFORCE(
            std::numeric_limits<double>::is_iec559,
            "WithinUlp matcher only supports platforms with "
            "IEEE-754 compatible floating point representation");
    }

    bool
    WithinUlpsMatcher::match(double const &candidate) const
    {
        if (kind_ == Detail::FloatingPointKind::Float)
        {
            return WithinUlpBound<float>(static_cast<float>(candidate),
                                         static_cast<float>(target_),
                                         maxUlps_);
        }
        if (kind_ == Detail::FloatingPointKind::Double)
        {
            return WithinUlpBound<double>(candidate, target_, maxUlps_);
        }
        CATCH_INTERNAL_ERROR("Unknown Detail::FloatingPointKind value");
    }

    std::string
    WithinUlpsMatcher::describe() const
    {
        std::ostringstream out;
        out << "is within " << maxUlps_ << " ULPs of ";
        if (kind_ == Detail::FloatingPointKind::Float)
        {
            AppendUlpInterval<float>(out,
                                     static_cast<float>(target_),
                                     maxUlps_,
                                     true);
        }
        else
        {
            AppendUlpInterval<double>(out, target_, maxUlps_, false);
        }
        return out.str();
    }

    WithinRelMatcher::WithinRelMatcher(double target, double epsilon)
        : target_(target)
        , epsilon_(epsilon)
    {
        CATCH_ENFORCE(
            epsilon_ >= 0.0,
            "Relative comparison with epsilon <  0 does not make sense.");
        CATCH_ENFORCE(
            epsilon_ < 1.0,
            "Relative comparison with epsilon >= 1 does not make sense.");
    }

    bool
    WithinRelMatcher::match(double const &candidate) const
    {
        const double scaled
            = epsilon_ * (std::max)(std::fabs(candidate), std::fabs(target_));
        const double effectiveMargin = std::isinf(scaled) ? 0.0 : scaled;
        return WithinMargin(candidate, target_, effectiveMargin);
    }

    std::string
    WithinRelMatcher::describe() const
    {
        Catch::ReusableStringStream stream;
        stream << "and " << Catch::Detail::stringify(target_) << " are within "
               << (epsilon_ * 100.0) << "% of each other";
        return stream.str();
    }

    bool
    IsNaNMatcher::match(double const &candidate) const
    {
        return std::isnan(candidate);
    }

    std::string
    IsNaNMatcher::describe() const
    {
        return "is NaN";
    }

    WithinAbsMatcher
    WithinAbs(double target, double margin)
    {
        return WithinAbsMatcher(target, margin);
    }

    WithinUlpsMatcher
    WithinULP(double target, std::uint64_t maxUlpDiff)
    {
        return WithinUlpsMatcher(target,
                                 maxUlpDiff,
                                 Detail::FloatingPointKind::Double);
    }

    WithinUlpsMatcher
    WithinULP(float target, std::uint64_t maxUlpDiff)
    {
        return WithinUlpsMatcher(target,
                                 maxUlpDiff,
                                 Detail::FloatingPointKind::Float);
    }

    WithinRelMatcher
    WithinRel(double target, double eps)
    {
        return WithinRelMatcher(target, eps);
    }

    WithinRelMatcher
    WithinRel(double target)
    {
        return WithinRelMatcher(target,
                                std::numeric_limits<double>::epsilon() * 100.0);
    }

    WithinRelMatcher
    WithinRel(float target, float eps)
    {
        return WithinRelMatcher(target, eps);
    }

    WithinRelMatcher
    WithinRel(float target)
    {
        return WithinRelMatcher(target,
                                std::numeric_limits<float>::epsilon() * 100.0f);
    }

    IsNaNMatcher
    IsNaN()
    {
        return IsNaNMatcher{};
    }
} // namespace Catch::Matchers
