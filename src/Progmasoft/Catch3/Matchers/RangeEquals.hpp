// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Internal/IsPermutation.hpp>
#include <Progmasoft/Catch3/Matchers/Templated.hpp>
#include <Progmasoft/Catch3/ToString.hpp>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>

namespace Catch::Matchers
{
    /// Matches a range with the elements of another in the same order. `Range`
    /// is a reference when the other range outlives the matcher.
    template<typename Range, typename Equality>
    class RangeEqualsMatcher final: public MatcherGenericBase
    {
    public:
        constexpr RangeEqualsMatcher(Range &&wanted, Equality equality)
            : wanted_(std::forward<Range>(wanted))
            , equality_(std::move(equality))
        {}

        template<typename Actual>
        constexpr bool
        match(Actual &&actual) const
        {
            using std::begin;
            using std::end;
            auto next = begin(wanted_);
            const auto last = end(wanted_);
            for (auto &&element : actual)
            {
                if (!(next != last) || !equality_(element, *next))
                {
                    return false;
                }
                ++next;
            }
            return !(next != last);
        }

    private:
        std::string
        describe() const override
        {
            return "elements are " + ::Catch::Detail::stringify(wanted_);
        }

        Range wanted_;
        Equality equality_;
    };

    /// Matches a range with the elements of another in any order.
    template<typename Range, typename Equality>
    class UnorderedRangeEqualsMatcher final: public MatcherGenericBase
    {
    public:
        constexpr UnorderedRangeEqualsMatcher(Range &&wanted, Equality equality)
            : wanted_(std::forward<Range>(wanted))
            , equality_(std::move(equality))
        {}

        template<typename Actual>
        constexpr bool
        match(Actual &&actual) const
        {
            using std::begin;
            using std::end;
            return ::Catch::Detail::is_permutation(begin(actual),
                                                   end(actual),
                                                   begin(wanted_),
                                                   end(wanted_),
                                                   equality_);
        }

    private:
        std::string
        describe() const override
        {
            return "unordered elements are "
                   + ::Catch::Detail::stringify(wanted_);
        }

        Range wanted_;
        Equality equality_;
    };

    namespace Detail
    {
        template<typename Range, typename Equality>
        inline constexpr bool
            kBorrowsOperands<RangeEqualsMatcher<Range, Equality>>
            = kBorrows<Range>;

        template<typename Range, typename Equality>
        inline constexpr bool
            kBorrowsOperands<UnorderedRangeEqualsMatcher<Range, Equality>>
            = kBorrows<Range>;
    } // namespace Detail

    template<typename Range, typename Equality = std::equal_to<>>
    [[nodiscard]] constexpr RangeEqualsMatcher<Range, Equality>
    RangeEquals(Range &&wanted, Equality equality = {})
    {
        return { std::forward<Range>(wanted), std::move(equality) };
    }

    template<typename T, typename Equality = std::equal_to<>>
    [[nodiscard]] constexpr RangeEqualsMatcher<std::initializer_list<T>,
                                               Equality>
    RangeEquals(std::initializer_list<T> wanted, Equality equality = {})
    {
        return { std::move(wanted), std::move(equality) };
    }

    template<typename Range, typename Equality = std::equal_to<>>
    [[nodiscard]] constexpr UnorderedRangeEqualsMatcher<Range, Equality>
    UnorderedRangeEquals(Range &&wanted, Equality equality = {})
    {
        return { std::forward<Range>(wanted), std::move(equality) };
    }

    template<typename T, typename Equality = std::equal_to<>>
    [[nodiscard]] constexpr UnorderedRangeEqualsMatcher<
        std::initializer_list<T>,
        Equality>
    UnorderedRangeEquals(std::initializer_list<T> wanted,
                         Equality equality = {})
    {
        return { std::move(wanted), std::move(equality) };
    }
} // namespace Catch::Matchers
