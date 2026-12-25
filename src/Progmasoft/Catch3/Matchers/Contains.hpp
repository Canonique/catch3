// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Matchers/Templated.hpp>
#include <Progmasoft/Catch3/ToString.hpp>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>

namespace Catch::Matchers
{
    namespace Detail
    {
        /// Whether `test` accepts some element. It reads no element after the
        /// first one accepted.
        template<typename Range, typename Test>
        [[nodiscard]] constexpr bool
        AnyElement(Range &&range, Test test)
        {
            for (auto &&element : range)
            {
                if (test(element))
                {
                    return true;
                }
            }
            return false;
        }
    } // namespace Detail

    /// Matches a range with an element equal to a given one. `T` is a
    /// reference when the given one outlives the matcher.
    template<typename T, typename Equality>
    class ContainsElementMatcher final: public MatcherGenericBase
    {
    public:
        constexpr ContainsElementMatcher(T &&wanted, Equality equality)
            : wanted_(std::forward<T>(wanted))
            , equality_(std::move(equality))
        {}

        template<typename Range>
        constexpr bool
        match(Range &&range) const
        {
            return Detail::AnyElement(range, [this](auto &&element) {
                return equality_(element, wanted_);
            });
        }

    private:
        std::string
        describe() const override
        {
            return "contains element " + ::Catch::Detail::stringify(wanted_);
        }

        T wanted_;
        Equality equality_;
    };

    /// Matches a range with an element that a matcher accepts.
    template<typename Matcher>
    class ContainsMatcherMatcher final: public MatcherGenericBase
    {
    public:
        constexpr explicit ContainsMatcherMatcher(Matcher &&matcher)
            : matcher_(std::forward<Matcher>(matcher))
        {}

        template<typename Range>
        constexpr bool
        match(Range &&range) const
        {
            return Detail::AnyElement(range, [this](auto &&element) {
                return matcher_.match(element);
            });
        }

    private:
        std::string
        describe() const override
        {
            return "contains element matching " + matcher_.toString();
        }

        Matcher matcher_;
    };

    namespace Detail
    {
        template<typename T, typename Equality>
        inline constexpr bool
            kBorrowsOperands<ContainsElementMatcher<T, Equality>> = kBorrows<T>;

        template<typename Matcher>
        inline constexpr bool kBorrowsOperands<ContainsMatcherMatcher<Matcher>>
            = kBorrows<Matcher>;
    } // namespace Detail

    template<typename T,
             typename Equality = std::equal_to<>,
             std::enable_if_t<!Detail::is_matcher_v<T>, int> = 0>
    [[nodiscard]] constexpr ContainsElementMatcher<T, Equality>
    Contains(T &&wanted, Equality equality = {})
    {
        return { std::forward<T>(wanted), std::move(equality) };
    }

    template<typename Matcher,
             std::enable_if_t<Detail::is_matcher_v<Matcher>, int> = 0>
    [[nodiscard]] constexpr ContainsMatcherMatcher<Matcher>
    Contains(Matcher &&matcher)
    {
        return ContainsMatcherMatcher<Matcher>{ std::forward<Matcher>(
            matcher) };
    }
} // namespace Catch::Matchers
